import {
  isFirebaseConfigured,
  getFirebaseInitError,
  initializeDeviceTree,
  listenToConnection,
  listenToLatest,
  listenToEvents,
  listenToHistory,
  sendPumpCommand,
  saveDeviceThresholds,
} from "./firebase.js";
await initializeDeviceTree();
const $ = (s) => document.querySelector(s);
const page = document.body.dataset.page;
const demoData = {
  current_A: 1.25,
  voltage_V: 12.1,
  flow_Lpm: 3.2,
  pressure_kPa: 115.2,
  predicted_state: "NORMAL",
  safety_state: "RUN_NORMAL",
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
let mainChart = null,
  stateChart = null,
  firebaseConnected = false;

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
function normalizeData(raw = {}) {
  const s = raw.sensors || raw;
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
      raw.predicted_state ?? raw.ai_state ?? "NORMAL",
    ).toUpperCase(),
    safety_state: String(
      raw.safety_state ?? raw.pump_state ?? "RUN_NORMAL",
    ).toUpperCase(),
    wifi_online: raw.wifi_online ?? raw.wifiOnline ?? true,
    timestamp: raw.timestamp ?? raw.updated_at ?? Date.now(),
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
function getStatus(data) {
  const s = data.safety_state,
    p = data.predicted_state;
  if (
    ["FAULT", "FAULT_STOP", "STOP_FAULT", "ERROR"].includes(s) ||
    ["FAULT", "ERROR"].includes(p)
  )
    return {
      key: "fault",
      title: "PHÁT HIỆN SỰ CỐ",
      desc: "Máy bơm đã chuyển sang trạng thái bảo vệ.",
      icon: "fa-triangle-exclamation",
    };
  if (["WARNING", "WARN"].includes(s) || !["NORMAL", "0"].includes(p)) {
    const title =
      p === "INLET_STARVATION"
        ? "THIẾU NƯỚC ĐẦU VÀO"
        : p === "OUTLET_RESTRICTION"
          ? "NGHI NGỜ TẮC ĐẦU RA"
          : "CẢNH BÁO BẤT THƯỜNG";
    return {
      key: "warning",
      title,
      desc: "Hệ thống đang theo dõi điều kiện bất thường.",
      icon: "fa-triangle-exclamation",
    };
  }
  if (["STOP", "IDLE", "OFF"].includes(s))
    return {
      key: "stopped",
      title: "MÁY BƠM ĐANG DỪNG",
      desc: "Máy bơm hiện không hoạt động.",
      icon: "fa-stop",
    };
  return {
    key: "normal",
    title: "HOẠT ĐỘNG BÌNH THƯỜNG",
    desc: "Máy bơm đang vận hành ổn định.",
    icon: "fa-check",
  };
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
  if ($("#wifiStatus"))
    $("#wifiStatus").textContent = data.wifi_online
      ? "Đang kết nối"
      : "Mất kết nối";
  if ($("#lastUpdate"))
    $("#lastUpdate").textContent = formatDateTime(data.timestamp);
  if ($("#aiState")) $("#aiState").textContent = data.predicted_state;
  const info = getStatus(data),
    card = $("#pumpStatusCard");
  if (card) {
    card.className = `status-card status-${info.key}`;
    if ($("#pumpStatusIcon"))
      $("#pumpStatusIcon").innerHTML = `<i class="fa-solid ${info.icon}"></i>`;
  }
  if ($("#pumpStatusText")) $("#pumpStatusText").textContent = info.title;
  if ($("#pumpStatusDescription"))
    $("#pumpStatusDescription").textContent = info.desc;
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
function setLatest(raw) {
  if (!raw) return;
  latestData = normalizeData(raw);
  updateMetrics(latestData);
  updateCharts(latestData);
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
      const level = String(e.severity || e.level || "info").toLowerCase();
      return {
        id:
          e.id ||
          e.event_id ||
          e.code ||
          `EVT-${String(index + 1).padStart(3, "0")}`,
        timestamp: e.timestamp || e.created_at || Date.now(),
        code: e.code || e.predicted_state || "SYSTEM_EVENT",
        message: e.message || e.description || e.text || "Sự kiện hệ thống",
        severity: ["fault", "error", "critical"].includes(level)
          ? "fault"
          : ["warning", "warn"].includes(level)
            ? "warning"
            : "info",
        action: e.action || e.action_taken || "Đã ghi nhận",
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
    setLatest(demoData);
    updateDistribution();
  }
  if (page === "history") {
    renderHistory();
    updateHistorySummary();
  }
  setInterval(() => {
    demoData.timestamp = Date.now();
    if (demoData.safety_state !== "STOP") {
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
    }
    if (page === "dashboard") setLatest(demoData);
  }, 2200);
}

async function startFirebase() {
  // Kiem tra Firebase da duoc cau hinh chua
  if (!isFirebaseConfigured()) {
    console.warn("Firebase chua duoc cau hinh!");
    setConnection(false, "Đang chạy chế độ DEMO");
    startDemo();
    showToast("Firebase chưa được cấu hình. Đang chạy DEMO.", "error");
    return;
  }

  try {
    // =====================================
    // 1. KHOI TAO CAY DU LIEU FIREBASE
    // =====================================
    const createdPaths = await initializeDeviceTree();

    console.log("Firebase initialized successfully!");

    if (createdPaths.length > 0) {
      console.log("Da tao cac nhanh:", createdPaths);
    } else {
      console.log("Cac nhanh Firebase da ton tai.");
    }

    // =====================================
    // 2. THEO DOI TRANG THAI KET NOI
    // =====================================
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

    // =====================================
    // 3. LANG NGHE DU LIEU CAM BIEN
    // =====================================
    listenToLatest(
      (raw) => {
        if (page === "dashboard" && raw) {
          setLatest(raw);
        }
      },
      (error) => {
        console.error("Latest listener:", error);
        showToast(
          "Không đọc được dữ liệu cảm biến. Kiểm tra Firebase Rules.",
          "error",
        );
      },
    );

    // =====================================
    // 4. LANG NGHE LICH SU CANH BAO
    // =====================================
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

    // =====================================
    // 5. LANG NGHE LICH SU DU LIEU
    // =====================================
    listenToHistory(
      (raw) => {
        allHistory = normalizeEvents(raw);
      },
      (error) => {
        console.error("History listener:", error);
      },
    );

    console.log("Da dang ky cac Firebase listeners.");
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
      demoData.safety_state = command === "STOP" ? "STOP" : "RUN_NORMAL";
      demoData.predicted_state = "NORMAL";
      demoData.timestamp = Date.now();
      if (page === "dashboard") setLatest(demoData);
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

  const thresholds = JSON.parse(
    localStorage.getItem("pump_thresholds") || "{}",
  );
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
    localStorage.setItem(
      "pump_thresholds",
      JSON.stringify({
        maxCurrent: values.max_current_A,
        minFlow: values.min_flow_Lpm,
        minPressure: values.min_pressure_kPa,
        maxPressure: values.max_pressure_kPa,
      }),
    );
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
  $("#thresholdForm")?.addEventListener("reset", () =>
    setTimeout(() => showToast("Đã khôi phục ngưỡng mặc định."), 0),
  );
}

if (page === "dashboard") initDashboard();
if (page === "history") initHistory();
if (page === "settings") initSettings();
if (isFirebaseConfigured()) startFirebase();
else startDemo();
