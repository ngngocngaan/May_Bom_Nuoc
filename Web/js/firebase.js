/*
 * FIREBASE REALTIME DATABASE CONNECTION - Smart Water Pump
 * ------------------------------------------------------------
 * CAY DU LIEU (ROOT = pump_system/device_01):
 *
 * ai_result   : ket qua Decision Tree (predicted_class, predicted_label, timestamp)
 * control     : web gui lenh + ESP32 phan hoi (ack)
 * metadata    : thong tin khoi tao (created_at)
 * telemetry   : du lieu cam bien realtime tu ESP32
 * status      : trang thai van hanh (state, pump_on, estop_active, last_seen)
 * fault_logs  : lich su su co, moi muc la 1 push_id (code, message, timestamp)
 *
 * Khong dat Firebase Admin SDK private key hoac database secret trong file nay.
 */
import { initializeApp } from "https://www.gstatic.com/firebasejs/10.12.5/firebase-app.js";
import {
  getDatabase,
  ref,
  onValue,
  get,
  update,
  set,
  push,
  query,
  limitToLast,
  serverTimestamp,
} from "https://www.gstatic.com/firebasejs/10.12.5/firebase-database.js";

const firebaseConfig = {
  apiKey: "AIzaSyD6RK9AVcOQhVDx252DR797j6_2pvMXt10",
  authDomain: "smart-water-pump-c6cdc.firebaseapp.com",
  databaseURL: "https://smart-water-pump-c6cdc-default-rtdb.firebaseio.com",
  projectId: "smart-water-pump-c6cdc",
  storageBucket: "smart-water-pump-c6cdc.firebasestorage.app",
  messagingSenderId: "276757281184",
  appId: "1:276757281184:web:14b5c354e8791333810cc5",
  measurementId: "G-GBLQCB5JTK",
};

const DEVICE_ID = "device_01"; // Doi neu ESP32 su dung device_id khac.
const ROOT_PATH = `pump_system/${DEVICE_ID}`;
const configReady =
  firebaseConfig.apiKey !== "YOUR_API_KEY" &&
  firebaseConfig.projectId !== "YOUR_PROJECT_ID" &&
  firebaseConfig.appId !== "YOUR_APP_ID" &&
  /(firebaseio\.com|firebasedatabase\.app)$/.test(firebaseConfig.databaseURL);

let db = null;
let initError = null;
if (configReady) {
  try {
    db = getDatabase(initializeApp(firebaseConfig));
  } catch (error) {
    initError = error;
    console.error("Firebase initialization error:", error);
  }
}

export const isFirebaseConfigured = () => Boolean(db);
export const getFirebaseInitError = () => initError;
export const getDeviceRootPath = () => ROOT_PATH;
function requireDb() {
  if (!db)
    throw new Error(
      "Firebase chua duoc cau hinh. Hay cap nhat js/firebase.js.",
    );
  return db;
}

// ===========================================
// KHOI TAO CAY DU LIEU FIREBASE
// ===========================================

// Gia tri mac dinh cua tung nhanh (tru fault_logs, xem ben duoi)
function buildDefaultTree() {
  return {
    // predicted_class: -1 NO_DATA, 0 NORMAL, 1 INLET_STARVATION, 2 OUTLET_RESTRICTION
    ai_result: {
      predicted_class: -1,
      predicted_label: "NO_DATA",
      timestamp: 0,
    },
    control: {
      ack: {
        message: "No command",
        result: "IDLE", // IDLE / ACCEPTED / REJECTED / EXECUTED
        timestamp: 0,
      },
      request_id: "",
      requested_at: 0,
      requested_command: "NONE", // NONE / START / STOP / RESET_FAULT
      requested_mode: "AUTO", // AUTO / MANUAL
    },
    metadata: {
      created_at: Date.now(),
    },
    telemetry: {
      current_a: 0, // INA219
      voltage_v: 0, // INA219
      flow_lpm: 0, // YF-S201
      pressure_kpa: 0, // MPS20N0040D + HX710B
      vibration_rms: 0, // MPU6050
      timestamp: 0,
    },
    status: {
      state: "STOP", // RUN / WARNING / STOP / FAULT
      pump_on: false, // trang thai MOSFET driver
      estop_active: false, // nut E-STOP cung
      last_seen: 0, // dung kiem tra ONLINE / OFFLINE
    },
  };
}

/**
 * Tao cay du lieu trong 1 lan ghi duy nhat (multi-path update).
 * - Mac dinh chi tao nhanh CHUA CO, khong ghi de du lieu dang chay.
 * - options.overwrite = true : dat lai 5 nhanh mac dinh ve gia tri ban dau
 *   (KHONG xoa fault_logs).
 * - options.seedFaultLog = true : them 1 muc "SYSTEM_INIT" vao fault_logs,
 *   vi Realtime Database khong luu nhanh rong nen khong co muc nao thi
 *   nhanh fault_logs se khong hien tren Console.
 */
export async function initializeDeviceTree({
  overwrite = false,
  seedFaultLog = true,
} = {}) {
  const database = requireDb();
  const tree = buildDefaultTree();
  const updates = {};
  const created = [];

  const keys = Object.keys(tree);
  if (overwrite) {
    keys.forEach((key) => {
      updates[`${ROOT_PATH}/${key}`] = tree[key];
      created.push(key);
    });
  } else {
    const snaps = await Promise.all(
      keys.map((key) => get(ref(database, `${ROOT_PATH}/${key}`))),
    );
    keys.forEach((key, i) => {
      if (!snaps[i].exists()) {
        updates[`${ROOT_PATH}/${key}`] = tree[key];
        created.push(key);
      }
    });
  }

  if (seedFaultLog) {
    const logsRef = ref(database, `${ROOT_PATH}/fault_logs`);
    const logsSnap = await get(logsRef);
    if (!logsSnap.exists()) {
      const pushId = push(logsRef).key;
      updates[`${ROOT_PATH}/fault_logs/${pushId}`] = {
        code: "SYSTEM_INIT",
        message: "Khoi tao co so du lieu",
        timestamp: Date.now(),
      };
      created.push("fault_logs");
    }
  }

  if (Object.keys(updates).length > 0) {
    await update(ref(database), updates);
  }

  console.log("FIREBASE INITIALIZATION SUCCESS");
  console.log("Created branches:", created.length ? created : "(none, da du)");
  return created;
}

// ===========================================
// LISTENERS (realtime)
// ===========================================

function listen(path, callback, onError, fallback, mapper = (v) => v) {
  return onValue(
    ref(requireDb(), path),
    (snap) => callback(snap.exists() ? mapper(snap.val()) : fallback),
    onError,
  );
}

// Trang thai ket noi Realtime Database: .info/connected
export function listenToConnection(callback, onError = console.error) {
  return onValue(
    ref(requireDb(), ".info/connected"),
    (snap) => callback(snap.val() === true),
    onError,
  );
}
// Cam bien: telemetry
export function listenToTelemetry(callback, onError = console.error) {
  return listen(`${ROOT_PATH}/telemetry`, callback, onError, null);
}
// Trang thai van hanh: status
export function listenToStatus(callback, onError = console.error) {
  return listen(`${ROOT_PATH}/status`, callback, onError, null);
}
// Ket qua AI: ai_result
export function listenToAiResult(callback, onError = console.error) {
  return listen(`${ROOT_PATH}/ai_result`, callback, onError, null);
}
// Lenh va phan hoi: control (gom ca ack)
export function listenToControl(callback, onError = console.error) {
  return listen(`${ROOT_PATH}/control`, callback, onError, null);
}
// Lich su su co: N muc moi nhat (mac dinh 50), tra ve mang moi -> cu
export function listenToFaultLogs(
  callback,
  onError = console.error,
  limit = 50,
) {
  return onValue(
    query(ref(requireDb(), `${ROOT_PATH}/fault_logs`), limitToLast(limit)),
    (snap) => {
      const list = [];
      snap.forEach((child) => {
        list.push({ id: child.key, ...child.val() });
      });
      callback(list.reverse());
    },
    onError,
  );
}

// Lich su mau do: history (nhanh tuy chon, cay moi khong tao san; neu chua co thi tra ve {})
export function listenToHistory(callback, onError = console.error) {
  return listen(`${ROOT_PATH}/history`, callback, onError, {});
}

// Alias de cac file cu van chay: latest -> telemetry, events -> fault_logs
export const listenToLatest = listenToTelemetry;
export const listenToEvents = listenToFaultLogs;

// ESP32 coi la ONLINE neu last_seen (Unix ms) moi hon timeoutMs
export function isDeviceOnline(lastSeen, timeoutMs = 15000) {
  return Number(lastSeen) > 0 && Date.now() - Number(lastSeen) < timeoutMs;
}

// ===========================================
// GHI DU LIEU
// ===========================================

// Web ghi lenh tai control. ESP32 phai subscribe, tu kiem tra an toan roi ghi control/ack.
export async function sendPumpCommand(command) {
  if (!["START", "STOP", "RESET_FAULT"].includes(command))
    throw new Error("Lenh dieu khien khong hop le.");
  await update(ref(requireDb(), `${ROOT_PATH}/control`), {
    requested_command: command,
    requested_mode: command === "START" ? "AUTO" : "MANUAL",
    requested_at: Date.now(),
    request_id: `${Date.now()}-${Math.random().toString(16).slice(2)}`,
  });
}

// Them 1 su co vao fault_logs (ESP32 cung ghi cung dinh dang: code, message, timestamp)
export async function appendFaultLog(code, message) {
  await push(ref(requireDb(), `${ROOT_PATH}/fault_logs`), {
    code,
    message,
    timestamp: Date.now(),
  });
}
export const appendDashboardEvent = ({ code = "EVENT", message = "" }) =>
  appendFaultLog(code, message);

// Luu nguong canh bao (nhanh settings chi duoc tao khi goi ham nay)
export async function saveDeviceThresholds(thresholds) {
  await set(ref(requireDb(), `${ROOT_PATH}/settings/thresholds`), {
    ...thresholds,
    updated_at: serverTimestamp(),
  });
}
