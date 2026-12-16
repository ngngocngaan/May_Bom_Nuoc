import {
  isFirebaseConfigured,
  getFirebaseInitError,
  initializeDeviceTree,
  listenToConnection,
  listenToLatest,
  listenToStatus,
  listenToAiResult,
  listenToControl,
  listenToEvents,
  listenToHistory,
  sendPumpCommand,
  appendFaultLog,
  saveDeviceThresholds,
  isDeviceOnline,
} from "./firebase.js";

const $ = (s) => document.querySelector(s);
const page = document.body.dataset.page;

// ================= CẤU HÌNH NGƯỠNG CẢNH BÁO MẶC ĐỊNH =================
const DEFAULT_THRESHOLDS = {
  maxCurrent: 2.5,
  minFlow: 1.0,
  minPressure: 20.0,
  maxPressure: 180.0,
};

const ALERT_TOAST_COOLDOWN_MS = 15000; // Giãn cách hiện lại toast cùng loại lỗi
const ALERT_LOG_COOLDOWN_MS = 30000; // Tránh spam fault_logs nếu giá trị dao động quanh ngưỡng
const lastAlertToastAt = new Map();
const lastAlertLogAt = new Map();
const activeLoggedAlerts = new Set(); // Ghi 1 lần mỗi đợt vượt ngưỡng, reset khi hết lỗi

function loadThresholds() {
  try {
    const saved = JSON.parse(localStorage.getItem("pump_thresholds") || "{}");
    const parseNum = (val, fallback) => {
      const n = Number(val);
      return val !== "" &&
        val !== undefined &&
        val !== null &&
        Number.isFinite(n)
        ? n
        : fallback;
    };
    return {
      maxCurrent: parseNum(
        saved.maxCurrent ?? saved.max_current_A,
        DEFAULT_THRESHOLDS.maxCurrent,
      ),
      minFlow: parseNum(
        saved.minFlow ?? saved.min_flow_Lpm,
        DEFAULT_THRESHOLDS.minFlow,
      ),
      minPressure: parseNum(
        saved.minPressure ?? saved.min_pressure_kPa,
        DEFAULT_THRESHOLDS.minPressure,
      ),
      maxPressure: parseNum(
        saved.maxPressure ?? saved.max_pressure_kPa,
        DEFAULT_THRESHOLDS.maxPressure,
      ),
    };
  } catch {
    return { ...DEFAULT_THRESHOLDS };
  }
}

let activeThresholds = loadThresholds();

window.addEventListener("storage", (event) => {
  if (event.key === "pump_thresholds") {
    activeThresholds = loadThresholds();
    if (page === "dashboard") updateMetrics(latestData);
  }
});

// ================= DỮ LIỆU DEMO & BIẾN TOÀN CỤC =================
const demoData = {
  current_A: 1.25,
  voltage_V: 12.1,
  flow_Lpm: 3.2,
  pressure_kPa: 115.2,
  predicted_state: "NORMAL",
  safety_state: "RUN",
  pump_on: true,
  estop_active: false,
  wifi_online: true,
  timestamp: Date.now(),
};

const demoEvents = [
  {
    id: "EVT-001",
    timestamp: Date.now() - 60000,
    code: "NORMAL",
    message: "Máy bơm hoạt động bình thường",
    severity: "info",
    action: "Tiếp tục giám sát",
  },
  {
    id: "EVT-002",
    timestamp: Date.now() - 8 * 60000,
    code: "FLOW_LOW",
    message: "Lưu lượng nước giảm so với mức tham chiếu",
    severity: "warning",
    action: "Đã ghi nhận cảnh báo",
  },
  {
    id: "EVT-003",
    timestamp: Date.now() - 24 * 60000,
    code: "OUTLET_RESTRICTION",
    message: "Phát hiện dấu hiệu tắc nghẽn đầu ra",
    severity: "fault",
    action: "Đã gửi yêu cầu kiểm tra bảo vệ",
  },
];

let latestData = { ...demoData },
  allEvents = [...demoEvents],
  allHistory = [];
let rawTelemetry = null,
  rawStatus = null,
  rawAiResult = null;
let mainChart = null,
  stateChart = null,
  firebaseConnected = false;

// Biến theo dõi phản hồi ACK từ ESP32 để không báo lại ACK cũ khi mới mở trang
let isFirstControlAckSync = true;
let lastAckSignature = "";

function showToast(message, type = "success") {
  const root = $("#toastContainer");
  if (!root) return;
  const item = document.createElement("div");
  item.className = `toast ${type}`;
  item.textContent = message;
  root.appendChild(item);
  setTimeout(() => item.remove(), 3600);
}

function updateClock() {
  const now = new Date();
  if ($("#liveClock"))
    $("#liveClock").textContent = now.toLocaleTimeString("vi-VN", {
      hour12: false,
    });
  if ($("#liveDate"))
    $("#liveDate").textContent = now.toLocaleDateString("vi-VN");
}
updateClock();
setInterval(updateClock, 1000);

function setConnection(connected, label) {
  const pill = $("#connectionPill"),
    dot = pill?.querySelector(".live-dot");
  if ($("#connectionText")) $("#connectionText").textContent = label;
  if ($("#sidebarConnection")) $("#sidebarConnection").textContent = label;
  if (dot) dot.classList.toggle("offline", !connected);
  const backend = $("#backendStatus"),
    status = $("#settingsConnectionState");
  const text = isFirebaseConfigured()
    ? connected
      ? "Đã kết nối"
      : "Mất kết nối"
    : "Chế độ DEMO";
  if (backend) {
    backend.textContent = text;
    backend.className = connected ? "text-success" : "";
  }
  if (status) status.textContent = text;
}

// ================= CHUẨN HÓA DỮ LIỆU TỪ FIREBASE =================
function normalizeData(raw = {}) {
  const s = raw.sensors || raw.telemetry || raw;
  const st = raw.status || {};
  const ai = raw.ai_result || {};

  const safetyState = String(
    st.state ?? raw.safety_state ?? raw.pump_state ?? "STOP",
  ).toUpperCase();

  const explicitPumpOn = st.pump_on ?? raw.pump_on;
  const isRunning =
    typeof explicitPumpOn === "boolean"
      ? explicitPumpOn
      : ![
          "STOP",
          "IDLE",
          "OFF",
          "FAULT",
          "FAULT_STOP",
          "STOP_FAULT",
          "ERROR",
        ].includes(safetyState);

  return {
    current_A: Number(
      s.current_A ?? s.current_a ?? s.current ?? demoData.current_A,
    ),
    voltage_V: Number(
      s.voltage_V ?? s.voltage_v ?? s.voltage ?? demoData.voltage_V,
    ),
    flow_Lpm: Number(s.flow_Lpm ?? s.flow_lpm ?? s.flow ?? demoData.flow_Lpm),
    pressure_kPa: Number(
      s.pressure_kPa ?? s.pressure_kpa ?? s.pressure ?? demoData.pressure_kPa,
    ),
    predicted_state: String(
      ai.predicted_label ?? raw.predicted_state ?? raw.ai_state ?? "NO_DATA",
    ).toUpperCase(),
    safety_state: safetyState,
    pump_on: isRunning,
    estop_active: Boolean(st.estop_active ?? raw.estop_active ?? false),
    wifi_online: raw.wifi_online ?? raw.wifiOnline ?? true,
    timestamp: s.timestamp ?? st.last_seen ?? raw.timestamp ?? Date.now(),
  };
}

function toMillis(value) {
  if (typeof value === "number") return value < 1e12 ? value * 1000 : value;
  const parsed = Date.parse(value);
  return Number.isNaN(parsed) ? Date.now() : parsed;
}

function formatDateTime(value) {
  const d = new Date(toMillis(value));
  return `${d.toLocaleTimeString("vi-VN", { hour12: false })} · ${d.toLocaleDateString("vi-VN")}`;
}

function escapeHtml(value) {
  return String(value ?? "").replace(
    /[&<>"']/g,
    (c) =>
      ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[
        c
      ],
  );
}

// ================= ĐÁNH GIÁ VƯỢT NGƯỠNG CẢM BIẾN =================
function evaluateThresholds(data) {
  const t = activeThresholds;
  const isStopped =
    !data.pump_on || ["STOP", "IDLE", "OFF"].includes(data.safety_state);

  const states = {
    current: {
      alert: false,
      muted: isStopped,
      text: isStopped ? "Đang dừng" : "Ổn định",
    },
    voltage: {
      alert: false,
      muted: isStopped,
      text: isStopped ? "Chế độ chờ" : "Ổn định",
    },
    flow: {
      alert: false,
      muted: isStopped,
      text: isStopped ? "Đang dừng" : "Ổn định",
    },
    pressure: {
      alert: false,
      muted: isStopped,
      text: isStopped ? "Đang dừng" : "Ổn định",
    },
  };
  const activeAlerts = [];

  if (data.current_A > t.maxCurrent) {
    states.current = {
      alert: true,
      muted: false,
      text: `Quá dòng (> ${t.maxCurrent} A)`,
    };
    activeAlerts.push({
      key: "OVER_CURRENT",
      severity: "warning",
      short: "Quá dòng",
      toast: `Cảnh báo quá dòng: ${data.current_A.toFixed(2)} A (ngưỡng ${t.maxCurrent} A)`,
    });
  }

  if (!isStopped) {
    if (data.flow_Lpm < t.minFlow) {
      states.flow = {
        alert: true,
        muted: false,
        text: `Lưu lượng thấp (< ${t.minFlow} L/p)`,
      };
      activeAlerts.push({
        key: "LOW_FLOW",
        severity: "warning",
        short: "Lưu lượng thấp",
        toast: `Cảnh báo lưu lượng thấp: ${data.flow_Lpm.toFixed(2)} L/phút (ngưỡng ${t.minFlow} L/phút)`,
      });
    }

    if (data.pressure_kPa > t.maxPressure) {
      states.pressure = {
        alert: true,
        muted: false,
        text: `Áp suất cao (> ${t.maxPressure} kPa)`,
      };
      activeAlerts.push({
        key: "HIGH_PRESSURE",
        severity: "warning",
        short: "Áp suất cao",
        toast: `Cảnh báo áp suất cao: ${data.pressure_kPa.toFixed(1)} kPa (ngưỡng ${t.maxPressure} kPa)`,
      });
    } else if (data.pressure_kPa < t.minPressure) {
      states.pressure = {
        alert: true,
        muted: false,
        text: `Áp suất thấp (< ${t.minPressure} kPa)`,
      };
      activeAlerts.push({
        key: "LOW_PRESSURE",
        severity: "warning",
        short: "Áp suất thấp",
        toast: `Cảnh báo áp suất thấp: ${data.pressure_kPa.toFixed(1)} kPa (ngưỡng ${t.minPressure} kPa)`,
      });
    }
  } else if (data.pressure_kPa > t.maxPressure) {
    states.pressure = {
      alert: true,
      muted: false,
      text: `Áp suất dư cao (> ${t.maxPressure} kPa)`,
    };
    activeAlerts.push({
      key: "HIGH_PRESSURE",
      severity: "warning",
      short: "Áp suất cao",
      toast: `Cảnh báo áp suất đường ống cao: ${data.pressure_kPa.toFixed(1)} kPa`,
    });
  }

  return { states, activeAlerts };
}

function recordThresholdAlertLog(alert) {
  const actionText = "Cảnh báo vượt ngưỡng trên Dashboard";
  if (isFirebaseConfigured()) {
    appendFaultLog(
      alert.key,
      alert.toast,
      alert.severity || "warning",
      actionText,
    ).catch((err) => {
      console.error("Không thể lưu lịch sử cảnh báo lên Firebase:", err);
    });
  } else {
    allEvents = [
      {
        id: `LOCAL-${Date.now().toString().slice(-4)}`,
        timestamp: Date.now(),
        code: alert.key,
        message: alert.toast,
        severity: alert.severity || "warning",
        action: actionText,
      },
      ...allEvents,
    ].slice(0, 50);
    renderRecentEvents();
    updateDistribution();
    renderHistory();
    updateHistorySummary();
  }
}

function notifyThresholdAlerts(activeAlerts) {
  const now = Date.now();
  const activeKeys = new Set(activeAlerts.map((a) => a.key));

  // Xóa trạng thái của các lỗi đã trở về bình thường
  for (const key of lastAlertToastAt.keys()) {
    if (!activeKeys.has(key)) lastAlertToastAt.delete(key);
  }
  for (const key of activeLoggedAlerts) {
    if (!activeKeys.has(key)) activeLoggedAlerts.delete(key);
  }

  activeAlerts.forEach((alert) => {
    // 1. Hiện thông báo toast (có giãn cách 15s)
    const lastToastTime = lastAlertToastAt.get(alert.key) || 0;
    if (now - lastToastTime >= ALERT_TOAST_COOLDOWN_MS) {
      showToast(alert.toast, "error");
      lastAlertToastAt.set(alert.key, now);
    }

    // 2. Tự động lưu vào fault_logs (1 lần mỗi đợt vượt ngưỡng, cách nhau tối thiểu 30s)
    const lastLogTime = lastAlertLogAt.get(alert.key) || 0;
    if (
      !activeLoggedAlerts.has(alert.key) &&
      now - lastLogTime >= ALERT_LOG_COOLDOWN_MS
    ) {
      activeLoggedAlerts.add(alert.key);
      lastAlertLogAt.set(alert.key, now);
      recordThresholdAlertLog(alert);
    }
  });
}

// ================= XỬ LÝ PHẢN HỒI ACK TỪ ESP32 =================
function handleControlAckUpdate(control) {
  const ack = control?.ack;
  if (!ack || !ack.result) return;

  const result = String(ack.result).toUpperCase();
  const timestamp = Number(ack.timestamp || 0);
  const message = String(ack.message || "").trim();
  const signature = `${result}|${timestamp}|${message}`;

  // Lần đọc đầu tiên khi mở trang: chỉ lưu mốc, không hiện toast cũ
  if (isFirstControlAckSync) {
    lastAckSignature = signature;
    isFirstControlAckSync = false;
    return;
  }

  if (result === "IDLE" || signature === lastAckSignature) return;
  lastAckSignature = signature;

  if (result === "EXECUTED") {
    showToast(
      `ESP32 đã thực thi: ${message || "Hoàn tất lệnh điều khiển."}`,
      "success",
    );
  } else if (result === "ACCEPTED") {
    showToast(
      `ESP32 đã tiếp nhận: ${message || "Đang xử lý lệnh..."}`,
      "success",
    );
  } else if (result === "REJECTED") {
    showToast(
      `ESP32 từ chối lệnh: ${message || "Đang kích hoạt khóa an toàn."}`,
      "error",
    );
  } else {
    showToast(`Phản hồi ESP32 (${result}): ${message}`, "success");
  }
}

// ================= XÁC ĐỊNH TRẠNG THÁI 2 KHUNG ĐẦU TRANG =================
function getStatus(data, activeAlerts = []) {
  const s = data.safety_state;
  const p = data.predicted_state;
  const isStoppedState = ["STOP", "IDLE", "OFF"].includes(s);
  const isFaultState =
    data.estop_active ||
    ["FAULT", "FAULT_STOP", "STOP_FAULT", "ERROR"].includes(s) ||
    ["FAULT", "ERROR"].includes(p);

  const isRunning = Boolean(data.pump_on) && !isStoppedState && !isFaultState;
  const power = isRunning
    ? {
        key: "normal",
        title: "HOẠT ĐỘNG",
        desc: "MOSFET đang dẫn, máy bơm đang cấp nước.",
        icon: "fa-power-off",
      }
    : {
        key: "stopped",
        title: "KHÔNG HOẠT ĐỘNG",
        desc: data.estop_active
          ? "Đã ngắt nguồn cứng do nút dừng khẩn cấp E-STOP."
          : isFaultState
            ? "Máy bơm đã tự động ngắt để bảo vệ thiết bị."
            : "Máy bơm hiện đang dừng.",
        icon: "fa-stop",
      };

  if (isFaultState) {
    return {
      power,
      alert: {
        key: "fault",
        title: data.estop_active ? "BẤT THƯỜNG (E-STOP)" : "BẤT THƯỜNG (SỰ CỐ)",
        desc: data.estop_active
          ? "Nút dừng khẩn cấp E-STOP đang được kích hoạt."
          : "Phát hiện sự cố nghiêm trọng, hệ thống đã khóa bảo vệ.",
        icon: "fa-triangle-exclamation",
      },
    };
  }

  const hasAiWarning =
    ["WARNING", "WARN"].includes(s) || !["NORMAL", "0", "NO_DATA"].includes(p);

  if (hasAiWarning || activeAlerts.length > 0) {
    const reason =
      p === "INLET_STARVATION"
        ? "Thiếu nước đầu vào (chạy khô)."
        : p === "OUTLET_RESTRICTION"
          ? "Nghi ngờ tắc nghẽn đường ống đầu ra."
          : activeAlerts.length > 0
            ? `Vượt ngưỡng cài đặt: ${activeAlerts.map((a) => a.short).join(", ")}.`
            : "Hệ thống phát hiện dấu hiệu vận hành bất thường.";

    return {
      power,
      alert: {
        key: "warning",
        title: "BẤT THƯỜNG",
        desc: reason,
        icon: "fa-triangle-exclamation",
      },
    };
  }

  return {
    power,
    alert: {
      key: "normal",
      title: "BÌNH THƯỜNG",
      desc: isRunning
        ? "Các thông số điện và thủy lực đều ổn định."
        : "Không ghi nhận dấu hiệu bất thường.",
      icon: "fa-check",
    },
  };
}

function applyMetricCardState(valueSelector, trendSelector, stateInfo) {
  const valueEl = $(valueSelector);
  const trendEl = $(trendSelector);
  const cardEl = valueEl?.closest(".metric-card");

  if (cardEl) {
    cardEl.classList.toggle("is-alert", stateInfo.alert);
    cardEl.classList.toggle("is-muted", !stateInfo.alert && stateInfo.muted);
  }
  if (trendEl) {
    trendEl.textContent = stateInfo.text;
    trendEl.classList.toggle("is-alert", stateInfo.alert);
    trendEl.classList.toggle("is-muted", !stateInfo.alert && stateInfo.muted);
  }
}

function updateMetrics(data) {
  const values = [
    ["#currentValue", data.current_A, 2],
    ["#voltageValue", data.voltage_V, 2],
    ["#flowValue", data.flow_Lpm, 2],
    ["#pressureValue", data.pressure_kPa, 1],
  ];
  values.forEach(([id, value, precision]) => {
    if ($(id)) $(id).textContent = Number(value).toFixed(precision);
  });

  const { states, activeAlerts } = evaluateThresholds(data);
  applyMetricCardState("#currentValue", "#currentTrend", states.current);
  applyMetricCardState("#voltageValue", "#voltageTrend", states.voltage);
  applyMetricCardState("#flowValue", "#flowTrend", states.flow);
  applyMetricCardState("#pressureValue", "#pressureTrend", states.pressure);

  notifyThresholdAlerts(activeAlerts);

  if ($("#wifiStatus"))
    $("#wifiStatus").textContent = data.wifi_online
      ? "Online (ESP32 đang hoạt động)"
      : "Offline (Mất tín hiệu ESP32)";
  if ($("#lastUpdate"))
    $("#lastUpdate").textContent = formatDateTime(data.timestamp);
  if ($("#aiState")) $("#aiState").textContent = data.predicted_state;

  const { power, alert } = getStatus(data, activeAlerts);

  const powerCard = $("#pumpPowerCard");
  if (powerCard) {
    powerCard.className = `status-card status-${power.key}`;
    if ($("#pumpPowerIcon"))
      $("#pumpPowerIcon").innerHTML = `<i class="fa-solid ${power.icon}"></i>`;
  }
  if ($("#pumpPowerText")) $("#pumpPowerText").textContent = power.title;
  if ($("#pumpPowerDescription"))
    $("#pumpPowerDescription").textContent = power.desc;

  const alertCard = $("#pumpStatusCard");
  if (alertCard) {
    alertCard.className = `status-card status-${alert.key}`;
    if ($("#pumpStatusIcon"))
      $("#pumpStatusIcon").innerHTML = `<i class="fa-solid ${alert.icon}"></i>`;
  }
  if ($("#pumpStatusText")) $("#pumpStatusText").textContent = alert.title;
  if ($("#pumpStatusDescription"))
    $("#pumpStatusDescription").textContent = alert.desc;
}

function chartOptions() {
  return {
    responsive: true,
    maintainAspectRatio: false,
    animation: false,
    interaction: { mode: "index", intersect: false },
    plugins: {
      legend: { display: false },
      tooltip: {
        backgroundColor: "#10284b",
        titleColor: "#fff",
        bodyColor: "#dbeaff",
      },
    },
    scales: {
      x: {
        grid: { color: "rgba(140,170,215,.09)" },
        ticks: { color: "#8299bd", maxTicksLimit: 7, font: { size: 9 } },
      },
      y: {
        beginAtZero: true,
        grid: { color: "rgba(140,170,215,.09)" },
        ticks: { color: "#8299bd", font: { size: 9 } },
      },
    },
  };
}

function initCharts() {
  if (typeof Chart === "undefined") return;
  const canvas = $("#mainChart");
  if (canvas)
    mainChart = new Chart(canvas, {
      type: "line",
      data: {
        labels: [],
        datasets: [
          {
            label: "Dòng điện (A)",
            data: [],
            borderColor: "#25a9ff",
            borderWidth: 2,
            pointRadius: 0,
            tension: 0.35,
          },
          {
            label: "Lưu lượng (L/phút)",
            data: [],
            borderColor: "#25d2d5",
            borderWidth: 2,
            pointRadius: 0,
            tension: 0.35,
          },
          {
            label: "Áp suất (kPa)",
            data: [],
            borderColor: "#ff9e39",
            borderWidth: 2,
            pointRadius: 0,
            tension: 0.35,
          },
        ],
      },
      options: chartOptions(),
    });
  const donut = $("#stateChart");
  if (donut)
    stateChart = new Chart(donut, {
      type: "doughnut",
      data: {
        labels: ["Bình thường", "Cảnh báo", "Lỗi"],
        datasets: [
          {
            data: [1, 0, 0],
            backgroundColor: ["#25d985", "#ffc34e", "#ff4c5b"],
            borderWidth: 0,
          },
        ],
      },
      options: {
        responsive: true,
        maintainAspectRatio: false,
        cutout: "78%",
        plugins: { legend: { display: false } },
      },
    });
}

function updateCharts(data) {
  if (!mainChart) return;
  mainChart.data.labels.push(
    new Date(toMillis(data.timestamp)).toLocaleTimeString("vi-VN", {
      hour: "2-digit",
      minute: "2-digit",
      second: "2-digit",
    }),
  );
  [data.current_A, data.flow_Lpm, data.pressure_kPa].forEach((v, i) =>
    mainChart.data.datasets[i].data.push(v),
  );
  const limit = Number($("#chartRange")?.value || 20);
  while (mainChart.data.labels.length > limit) {
    mainChart.data.labels.shift();
    mainChart.data.datasets.forEach((ds) => ds.data.shift());
  }
  mainChart.update("none");
}

function setLatest(raw, pushChart = true) {
  if (!raw) return;
  latestData = normalizeData(raw);
  updateMetrics(latestData);
  if (pushChart) updateCharts(latestData);
}

function syncFirebaseSnapshot(pushChart = false) {
  if (page !== "dashboard") return;
  if (!rawTelemetry && !rawStatus && !rawAiResult) return;

  const merged = {
    ...(rawTelemetry || {}),
    status: rawStatus || {},
    ai_result: rawAiResult || {},
    wifi_online: rawStatus ? isDeviceOnline(rawStatus.last_seen) : true,
    timestamp:
      rawTelemetry?.timestamp ||
      rawStatus?.last_seen ||
      rawAiResult?.timestamp ||
      Date.now(),
  };

  setLatest(merged, pushChart);
}

// ================= PHÂN LOẠI MỨC ĐỘ SEVERITY KHI ĐỌC TỪ FIREBASE =================
function inferSeverity(e) {
  const explicit = String(e.severity || e.level || "")
    .trim()
    .toLowerCase();

  if (["fault", "error", "critical", "danger"].includes(explicit)) {
    return "fault";
  }
  if (["warning", "warn"].includes(explicit)) {
    return "warning";
  }
  if (["info", "normal", "ok"].includes(explicit)) {
    return "info";
  }

  // Suy luận từ code/message nếu bản ghi từ ESP32 không có trường severity
  const code = String(e.code || e.predicted_state || "").toUpperCase();
  const msg = String(e.message || e.description || e.text || "").toLowerCase();

  const faultKeywords = [
    "ESTOP",
    "FAULT",
    "ERROR",
    "INLET_STARVATION",
    "OUTLET_RESTRICTION",
    "HIGH_VIBRATION",
    "DRY_RUN",
    "OVERLOAD",
    "WIRE_BREAK",
    "LOCK",
  ];
  if (
    faultKeywords.some((k) => code.includes(k)) ||
    msg.includes("protection triggered") ||
    msg.includes("sự cố") ||
    msg.includes("ngắt bảo vệ")
  ) {
    return "fault";
  }

  const warningKeywords = [
    "WARN",
    "OVER_CURRENT",
    "LOW_FLOW",
    "FLOW_LOW",
    "LOW_PRESSURE",
    "HIGH_PRESSURE",
    "THRESHOLD",
    "ABNORMAL",
  ];
  if (
    warningKeywords.some((k) => code.includes(k)) ||
    msg.includes("cảnh báo") ||
    msg.includes("vượt ngưỡng")
  ) {
    return "warning";
  }

  const infoKeywords = [
    "SYSTEM_INIT",
    "NORMAL",
    "START",
    "STOP",
    "RESET",
    "INFO",
  ];
  if (infoKeywords.some((k) => code.includes(k))) {
    return "info";
  }

  return "warning";
}

function normalizeEvents(raw) {
  const list = Array.isArray(raw)
    ? raw
    : Object.entries(raw || {}).map(([id, value]) => ({
        id,
        ...(value || {}),
      }));
  return list
    .map((e, index) => {
      const severity = inferSeverity(e);
      return {
        id:
          e.id ||
          e.event_id ||
          e.code ||
          `EVT-${String(index + 1).padStart(3, "0")}`,
        timestamp: e.timestamp || e.created_at || Date.now(),
        code: e.code || e.predicted_state || "SYSTEM_EVENT",
        message: e.message || e.description || e.text || "Sự kiện hệ thống",
        severity,
        action:
          e.action ||
          e.action_taken ||
          (severity === "fault"
            ? "Đã kích hoạt ngắt bảo vệ"
            : severity === "warning"
              ? "Đã ghi nhận cảnh báo"
              : "Đã ghi nhận"),
      };
    })
    .sort((a, b) => toMillis(b.timestamp) - toMillis(a.timestamp));
}

function updateDistribution() {
  const count = (level) => allEvents.filter((e) => e.severity === level).length;
  const normal = count("info"),
    warning = count("warning"),
    fault = count("fault"),
    total = Math.max(1, normal + warning + fault);
  if ($("#normalPercent"))
    $("#normalPercent").textContent = `${Math.round((normal / total) * 100)}%`;
  if ($("#normalCount")) $("#normalCount").textContent = normal;
  if ($("#warningCount")) $("#warningCount").textContent = warning;
  if ($("#faultCount")) $("#faultCount").textContent = fault;
  if (stateChart) {
    stateChart.data.datasets[0].data = [normal, warning, fault];
    stateChart.update();
  }
}

function renderRecentEvents() {
  const root = $("#recentAlerts");
  if (!root) return;
  if (!allEvents.length) {
    root.innerHTML = `<div class="empty-state"><i class="fa-regular fa-clock"></i><span>Chưa có sự kiện.</span></div>`;
    return;
  }
  root.innerHTML = allEvents
    .slice(0, 3)
    .map((e) => {
      const icon =
        e.severity === "fault"
          ? "fa-circle-exclamation"
          : e.severity === "warning"
            ? "fa-triangle-exclamation"
            : "fa-check";
      return `<div class="recent-item"><span class="event-icon ${e.severity}"><i class="fa-solid ${icon}"></i></span><div><div class="event-title">${escapeHtml(e.message)}</div><div class="event-time">${formatDateTime(e.timestamp)}</div></div></div>`;
    })
    .join("");
}

function renderHistory() {
  const body = $("#historyTableBody");
  if (!body) return;
  const search = ($("#historySearch")?.value || "").trim().toLowerCase();
  const severity = $("#severityFilter")?.value || "all",
    code = $("#eventFilter")?.value || "all";
  const list = allEvents.filter((e) => {
    const haystack = `${e.id} ${e.code} ${e.message} ${e.action}`.toLowerCase();
    return (
      (!search || haystack.includes(search)) &&
      (severity === "all" || e.severity === severity) &&
      (code === "all" ||
        e.code === code ||
        (code === "FAULT" && e.severity === "fault"))
    );
  });
  if ($("#historyResultCount"))
    $("#historyResultCount").textContent = `${list.length} bản ghi`;
  if (!list.length) {
    body.innerHTML = `<tr><td colspan="5" class="table-empty">Không tìm thấy sự kiện phù hợp.</td></tr>`;
    return;
  }
  body.innerHTML = list
    .map((e) => {
      const label =
        e.severity === "fault"
          ? "Sự cố"
          : e.severity === "warning"
            ? "Cảnh báo"
            : "Thông tin";
      return `<tr><td>${escapeHtml(formatDateTime(e.timestamp))}</td><td><code>${escapeHtml(e.id)}</code></td><td>${escapeHtml(e.message)}</td><td><span class="badge ${e.severity}">${label}</span></td><td>${escapeHtml(e.action)}</td></tr>`;
    })
    .join("");
}

function updateHistorySummary() {
  const count = (level) => allEvents.filter((e) => e.severity === level).length;
  if ($("#totalEvents")) $("#totalEvents").textContent = allEvents.length;
  if ($("#normalEvents")) $("#normalEvents").textContent = count("info");
  if ($("#warningEvents")) $("#warningEvents").textContent = count("warning");
  if ($("#faultEvents")) $("#faultEvents").textContent = count("fault");
}

function startDemo() {
  setConnection(false, "Chế độ DEMO · Chưa kết nối Firebase");
  if (page === "dashboard") {
    setLatest(demoData, true);
    updateDistribution();
  }
  if (page === "history") {
    renderHistory();
    updateHistorySummary();
  }
  setInterval(() => {
    demoData.timestamp = Date.now();
    if (demoData.pump_on && demoData.safety_state !== "STOP") {
      demoData.current_A = Math.max(
        0.5,
        demoData.current_A + (Math.random() - 0.5) * 0.06,
      );
      demoData.voltage_V = Math.max(
        11.7,
        Math.min(12.5, demoData.voltage_V + (Math.random() - 0.5) * 0.04),
      );
      demoData.flow_Lpm = Math.max(
        0,
        demoData.flow_Lpm + (Math.random() - 0.5) * 0.16,
      );
      demoData.pressure_kPa = Math.max(
        0,
        demoData.pressure_kPa + (Math.random() - 0.5) * 1.1,
      );
    } else {
      demoData.current_A = 0.02;
      demoData.flow_Lpm = 0;
    }
    if (page === "dashboard") setLatest(demoData, true);
  }, 2200);
}

async function startFirebase() {
  if (!isFirebaseConfigured()) {
    setConnection(false, "Đang chạy chế độ DEMO");
    startDemo();
    showToast("Firebase chưa được cấu hình. Đang chạy DEMO.", "error");
    return;
  }

  try {
    // Khởi tạo cây dữ liệu duy nhất 1 lần tại đây
    await initializeDeviceTree();

    // 1. Trạng thái kết nối Firebase
    listenToConnection(
      (connected) => {
        firebaseConnected = connected;
        setConnection(
          connected,
          connected ? "Đã kết nối Firebase" : "Mất kết nối Firebase",
        );
      },
      (error) => {
        console.error("Connection error:", error);
        setConnection(false, "Lỗi kết nối Firebase");
      },
    );

    // 2. Nhánh /telemetry (thông số cảm biến)
    listenToLatest(
      (raw) => {
        if (raw) {
          rawTelemetry = raw;
          syncFirebaseSnapshot(true);
        }
      },
      (error) => {
        console.error("Telemetry listener:", error);
        showToast(
          "Không đọc được dữ liệu cảm biến. Kiểm tra Firebase Rules.",
          "error",
        );
      },
    );

    // 3. Nhánh /status (trạng thái hoạt động pump_on, state, estop_active, last_seen)
    listenToStatus(
      (raw) => {
        if (raw) {
          rawStatus = raw;
          syncFirebaseSnapshot(false);
        }
      },
      (error) => {
        console.error("Status listener:", error);
      },
    );

    // 4. Nhánh /ai_result (nhãn phân loại Decision Tree)
    listenToAiResult(
      (raw) => {
        if (raw) {
          rawAiResult = raw;
          syncFirebaseSnapshot(false);
        }
      },
      (error) => {
        console.error("AI result listener:", error);
      },
    );

    // 5. Nhánh /control (lắng nghe phản hồi control/ack từ ESP32)
    listenToControl(
      (control) => {
        if (control) {
          handleControlAckUpdate(control);
        }
      },
      (error) => {
        console.error("Control listener:", error);
      },
    );

    // 6. Nhánh /fault_logs (lịch sử cảnh báo & sự cố)
    listenToEvents(
      (raw) => {
        allEvents = normalizeEvents(raw);
        renderRecentEvents();
        updateDistribution();
        renderHistory();
        updateHistorySummary();
      },
      (error) => {
        console.error("Events listener:", error);
      },
    );

    // 7. Nhánh /history
    listenToHistory(
      (raw) => {
        allHistory = normalizeEvents(raw);
      },
      (error) => {
        console.error("History listener:", error);
      },
    );
  } catch (error) {
    console.error("Firebase startup error:", error);
    setConnection(false, "Lỗi kết nối Firebase");
    startDemo();
    showToast("Không thể khởi tạo Firebase: " + error.message, "error");
  }
}

async function handlePumpCommand(command) {
  const action = command === "STOP" ? "dừng máy bơm" : "khởi động máy bơm";
  if (!window.confirm(`Bạn có chắc chắn muốn ${action}?`)) return;
  try {
    if (isFirebaseConfigured()) {
      await sendPumpCommand(command);
      showToast(`Đã gửi lệnh ${command} đến ESP32. Chờ thiết bị xác nhận.`);
    } else {
      demoData.safety_state = command === "STOP" ? "STOP" : "RUN";
      demoData.pump_on = command !== "STOP";
      demoData.predicted_state = command === "STOP" ? "NO_DATA" : "NORMAL";
      demoData.timestamp = Date.now();
      if (page === "dashboard") setLatest(demoData, true);
      showToast(`Chế độ DEMO: đã mô phỏng lệnh ${command}.`);
    }
  } catch (error) {
    console.error(error);
    showToast(`Không gửi được lệnh ${command}: ${error.message}`, "error");
  }
}

function initDashboard() {
  initCharts();
  $("#stopPumpBtn")?.addEventListener("click", () => handlePumpCommand("STOP"));
  $("#startPumpBtn")?.addEventListener("click", () =>
    handlePumpCommand("START"),
  );
  $("#chartRange")?.addEventListener("change", () => {
    if (!mainChart) return;
    const max = Number($("#chartRange").value);
    while (mainChart.data.labels.length > max) {
      mainChart.data.labels.shift();
      mainChart.data.datasets.forEach((ds) => ds.data.shift());
    }
    mainChart.update("none");
  });
  renderRecentEvents();
}

function initHistory() {
  $("#historySearch")?.addEventListener("input", renderHistory);
  $("#severityFilter")?.addEventListener("change", renderHistory);
  $("#eventFilter")?.addEventListener("change", renderHistory);
  $("#refreshHistoryBtn")?.addEventListener("click", () => {
    renderHistory();
    updateHistorySummary();
    showToast("Đã làm mới danh sách sự kiện.");
  });
  renderHistory();
  updateHistorySummary();
}

function initSettings() {
  const profile = JSON.parse(localStorage.getItem("pump_profile") || "{}");
  const name = $("#profileName"),
    email = $("#profileEmail");
  if (name && profile.name) name.value = profile.name;
  if (email && profile.email) email.value = profile.email;
  const displayName = profile.name || "Người dùng";
  if ($("#profileDisplayName"))
    $("#profileDisplayName").textContent = displayName;
  if ($("#headerUserName")) $("#headerUserName").textContent = displayName;

  const thresholds = loadThresholds();
  [
    ["maxCurrent", "maxCurrent"],
    ["minFlow", "minFlow"],
    ["minPressure", "minPressure"],
    ["maxPressure", "maxPressure"],
  ].forEach(([id, key]) => {
    if ($(`#${id}`) && thresholds[key] !== undefined)
      $(`#${id}`).value = thresholds[key];
  });

  $("#profileForm")?.addEventListener("submit", (event) => {
    event.preventDefault();
    const data = {
      name: name.value.trim() || "Người dùng",
      email: email.value.trim(),
    };
    localStorage.setItem("pump_profile", JSON.stringify(data));
    if ($("#profileDisplayName"))
      $("#profileDisplayName").textContent = data.name;
    if ($("#headerUserName")) $("#headerUserName").textContent = data.name;
    showToast("Đã lưu hồ sơ trên trình duyệt.");
  });

  $("#thresholdForm")?.addEventListener("submit", async (event) => {
    event.preventDefault();
    const values = {
      max_current_A: Number($("#maxCurrent").value),
      min_flow_Lpm: Number($("#minFlow").value),
      min_pressure_kPa: Number($("#minPressure").value),
      max_pressure_kPa: Number($("#maxPressure").value),
    };
    if (values.min_pressure_kPa > values.max_pressure_kPa) {
      showToast("Áp suất tối thiểu không thể lớn hơn áp suất tối đa.", "error");
      return;
    }

    activeThresholds = {
      maxCurrent: values.max_current_A,
      minFlow: values.min_flow_Lpm,
      minPressure: values.min_pressure_kPa,
      maxPressure: values.max_pressure_kPa,
    };
    localStorage.setItem("pump_thresholds", JSON.stringify(activeThresholds));

    if (isFirebaseConfigured()) {
      try {
        await saveDeviceThresholds(values);
        showToast("Đã lưu ngưỡng cảnh báo lên Firebase.");
      } catch (error) {
        console.error(error);
        showToast("Đã lưu cục bộ nhưng chưa ghi được Firebase.", "error");
      }
    } else showToast("Đã lưu ngưỡng trên trình duyệt (chế độ DEMO).");
  });

  $("#thresholdForm")?.addEventListener("reset", () => {
    activeThresholds = { ...DEFAULT_THRESHOLDS };
    localStorage.setItem("pump_thresholds", JSON.stringify(activeThresholds));
    setTimeout(() => {
      if ($("#maxCurrent"))
        $("#maxCurrent").value = DEFAULT_THRESHOLDS.maxCurrent;
      if ($("#minFlow")) $("#minFlow").value = DEFAULT_THRESHOLDS.minFlow;
      if ($("#minPressure"))
        $("#minPressure").value = DEFAULT_THRESHOLDS.minPressure;
      if ($("#maxPressure"))
        $("#maxPressure").value = DEFAULT_THRESHOLDS.maxPressure;
      showToast("Đã khôi phục ngưỡng mặc định.");
    }, 0);
  });
}

if (page === "dashboard") initDashboard();
if (page === "history") initHistory();
if (page === "settings") initSettings();
if (isFirebaseConfigured()) startFirebase();
else startDemo();
