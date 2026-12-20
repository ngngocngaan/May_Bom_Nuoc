/*
 * NetworkTask.cpp — Toàn bộ phần mạng chạy ở Core 0
 *
 * Luồng cấu hình Wi-Fi (Mục 3.3.2-4):
 *   Khởi động -> đọc SSID/Pass từ NVS -> WiFi.begin()
 *      |- thất bại / mất mạng kéo dài / chưa có cấu hình -> mở Captive Portal KHÔNG CHẶN (tự viết bằng WebServer+DNSServer)
 *      |- giữ nút >= 5 s                                  -> mở Captive Portal
 *   Mất mạng tạm thời -> thử lại theo chu kỳ giãn cách (backoff), giữ nguyên cấu hình cũ.
 * Mọi thứ ở đây chạy trong tác vụ riêng, nên Core 1 (bảo vệ bơm) KHÔNG bao giờ bị chặn.
 */
#include "NetworkTask.h"
#include "Config.h"
#include "MqttManager.h"
#include "FirebaseManager.h"
#include "SystemLogic.h"
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <time.h>

namespace NetLink {

static WebServer    s_web(80);                 // trang cấu hình Wi-Fi (có sẵn trong core ESP32, không cần cài thêm thư viện)
static DNSServer    s_dns;                     // DNS "bắt mọi tên miền" để điện thoại tự bật trang Captive Portal
static Preferences  s_prefs;
static String       s_ssid, s_pass;            // cấu hình đang lưu trong NVS

static volatile bool s_portalReq = false;
static QueueHandle_t s_inbox = nullptr;        // hộp thư lệnh từ task MQTT

static bool     s_online = false, s_connecting = false;
static bool     s_portalActive = false, s_portalByUser = false;
static uint8_t  s_attempt = 0;
static uint32_t s_connectStartMs = 0, s_lastAttemptMs = 0, s_lastOnlineMs = 0;
static uint32_t s_portalClosedMs = 0, s_credCheckMs = 0;

// quản lý năng lượng
static uint8_t  s_fsm = FSM_IDLE;
static int      s_pwr = -1;                    // -1 chưa đặt, 1 = IDLE (tiết kiệm), 0 = ACTIVE
static uint32_t s_wakeHoldUntilMs = 0;

bool online() { return s_online; }
void requestPortal() { s_portalReq = true; }

void submitRemoteCommand(Cmd_t c) {
  if (s_inbox) xQueueSend(s_inbox, &c, 0);
}

// =====================================================================
// NVS: lưu / đọc cấu hình Wi-Fi (key-value, có wear-leveling)
// =====================================================================
static void loadCreds() {
  s_prefs.begin(NVS_NAMESPACE_WIFI, true);                       // true = chỉ đọc
  s_ssid = s_prefs.getString("ssid", "");
  s_pass = s_prefs.getString("pass", "");
  s_prefs.end();
  Serial.printf("[NET] NVS: ssid=\"%s\" %s\n", s_ssid.c_str(), s_ssid.length() ? "" : "(chua co cau hinh)");
}

static void saveCreds() {
  s_prefs.begin(NVS_NAMESPACE_WIFI, false);
  s_prefs.putString("ssid", s_ssid);                             // >>> NOTE: ghi SSID/Pass vào Flash NVS
  s_prefs.putString("pass", s_pass);
  s_prefs.end();
  Serial.printf("[NET] Da luu cau hinh Wi-Fi moi vao NVS: %s\n", s_ssid.c_str());
}

static bool s_credsDirty = false;               // đã nhập mạng mới qua Portal, chờ kết nối thành công mới ghi NVS
static String s_oldSsid, s_oldPass;             // cấu hình cũ, dùng để quay lại nếu mạng mới không kết nối được

static void persistCredsIfChanged() {
  String ssid = WiFi.SSID(), pass = WiFi.psk();
  if (ssid.length() && (s_credsDirty || ssid != s_ssid || pass != s_pass)) {   // chỉ ghi Flash khi có thay đổi
    s_ssid = ssid; s_pass = pass;
    saveCreds();
    s_credsDirty = false;
  }
}

// =====================================================================
// Quản lý năng lượng (Mục 2.3.1)
// =====================================================================
static void applyPower(bool idle) {
  int want = idle ? 1 : 0;
  if (s_pwr == want) return;
  s_pwr = want;
  if (idle) {
    WiFi.setSleep(WIFI_PS_MODE_IDLE);                            // >>> NOTE: Modem-Sleep theo chu kỳ DTIM
    setCpuFrequencyMhz(CPU_FREQ_IDLE_MHZ);                       // >>> NOTE: hạ xung nhịp khi bơm nghỉ
    Serial.printf("[PWR] IDLE: CPU %d MHz + Modem-Sleep\n", CPU_FREQ_IDLE_MHZ);
  } else {
    setCpuFrequencyMhz(CPU_FREQ_ACTIVE_MHZ);                     // trả xung nhịp tối đa TRƯỚC
    WiFi.setSleep(WIFI_PS_MODE_ACTIVE);
    Serial.printf("[PWR] ACTIVE: CPU %d MHz\n", CPU_FREQ_ACTIVE_MHZ);
  }
}

// Ngủ chỉ khi: FSM = IDLE, MQTT đã kết nối (TLS handshake xong), và không còn trong thời gian "giữ thức" sau lệnh
static void updatePower() {
  bool wantIdle = (s_fsm == FSM_IDLE) && MqttLink::connected() && ((int32_t)(millis() - s_wakeHoldUntilMs) > 0);
  applyPower(wantIdle);
}

// =====================================================================
// Captive Portal không chặn (WebServer + DNSServer, chạy trong vòng lặp của Task_Network_MQTTS)
// =====================================================================
static uint32_t s_portalStartMs = 0, s_saveAtMs = 0;
static bool     s_saveReq = false;

static String esc(const String &t) {                              // chống chèn HTML từ tên Wi-Fi
  String o;
  for (size_t k = 0; k < t.length(); k++) {
    char c = t[k];
    if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;";
    else if (c == '\'') o += "&#39;"; else if (c == '"') o += "&quot;"; else o += c;
  }
  return o;
}

static void handleRoot() {
  String h = "<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
             "<title>Cau hinh Wi-Fi may bom</title><style>body{font-family:sans-serif;max-width:420px;margin:20px auto;padding:0 12px}"
             "input,select,button{width:100%;padding:10px;margin:6px 0;font-size:16px;box-sizing:border-box}"
             "button{background:#0a7;color:#fff;border:0;border-radius:6px}</style></head><body>"
             "<h2>Cấu hình Wi-Fi máy bơm</h2><form method='POST' action='/save'><label>Chọn mạng quanh đây</label>"
             "<select onchange=\"document.getElementById('n').value=this.value\"><option value=''>-- chọn --</option>";
  int n = WiFi.scanNetworks();                                    // quét đồng bộ (vài giây) — chỉ ảnh hưởng Core 0
  for (int k = 0; k < n; k++) {
    String ss = esc(WiFi.SSID(k));
    h += "<option value='" + ss + "'>" + ss + " (" + String(WiFi.RSSI(k)) + " dBm)</option>";
  }
  WiFi.scanDelete();
  h += "</select><label>Tên Wi-Fi (SSID)</label><input id='n' name='ssid' required>"
       "<label>Mật khẩu</label><input name='pass' type='password'><button>Lưu và kết nối</button></form></body></html>";
  s_web.send(200, "text/html; charset=utf-8", h);
}

static void handleSave() {
  String ssid = s_web.arg("ssid"), pass = s_web.arg("pass");
  if (ssid.length() == 0) { s_web.send(400, "text/plain", "Thieu SSID"); return; }
  s_web.send(200, "text/html; charset=utf-8",
             "<meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
             "<h3>Đã nhận. Thiết bị đang kết nối tới \"" + esc(ssid) + "\"...</h3><p>Bạn có thể đóng trang này.</p>");
  s_oldSsid = s_ssid; s_oldPass = s_pass;                        // giữ cấu hình cũ phòng khi nhập sai mật khẩu
  s_ssid = ssid; s_pass = pass;
  s_credsDirty = true;                                           // CHỈ ghi NVS sau khi kết nối thành công
  s_saveAtMs = millis(); s_saveReq = true;
}

static void handleNotFound() {                                   // mọi URL khác (kể cả URL dò captive của điện thoại) -> trang cấu hình
  s_web.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
  s_web.send(302, "text/plain", "");
}

static void startPortal(bool byUser) {
  Serial.println("[NET] Mo Captive Portal (khong chan) - ket noi Wi-Fi " PORTAL_AP_NAME " roi mo trinh duyet (192.168.4.1)");
  WiFi.mode(WIFI_AP_STA);                                        // AP để cấu hình + STA vẫn tiếp tục thử nối mạng cũ
  WiFi.softAP(PORTAL_AP_NAME, strlen(PORTAL_AP_PASS) ? PORTAL_AP_PASS : NULL);
  s_dns.start(53, "*", WiFi.softAPIP());                         // >>> NOTE: DNS bắt mọi tên miền về thiết bị
  s_web.on("/", HTTP_GET, handleRoot);
  s_web.on("/save", HTTP_POST, handleSave);
  s_web.onNotFound(handleNotFound);
  s_web.begin();
  s_portalActive = true;
  s_portalByUser = byUser;
  s_portalStartMs = millis();
}

static void stopPortal() {
  s_web.stop();
  s_dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  s_portalActive = false;
  s_portalClosedMs = millis();
  if (s_credsDirty && WiFi.status() != WL_CONNECTED) {           // mạng mới không kết nối được -> quay về cấu hình cũ
    s_ssid = s_oldSsid; s_pass = s_oldPass; s_credsDirty = false;
    Serial.println("[NET] Mang moi khong ket noi duoc, quay ve cau hinh cu");
  }
  s_connecting = false; s_attempt = 0; s_lastAttemptMs = 0;      // thử kết nối lại ngay
  Serial.println("[NET] Captive Portal da dong");
}

// Gọi mỗi vòng lặp khi Portal đang mở — KHÔNG chặn
static void portalProcess(uint32_t now) {
  s_dns.processNextRequest();
  s_web.handleClient();
  if (s_saveReq && now - s_saveAtMs > 1500) {                    // chờ trình duyệt nhận xong trang xác nhận rồi mới đổi mạng
    s_saveReq = false;
    s_portalByUser = false;                                      // sau khi lưu: tự đóng Portal khi kết nối được
    WiFi.disconnect(false, false);
    s_connecting = false; s_attempt = 0; s_lastAttemptMs = 0;
  }
  if (now - s_portalStartMs >= (uint32_t)PORTAL_TIMEOUT_S * 1000UL) stopPortal();   // >>> NOTE: hết thời gian chờ
}

// =====================================================================
// Kết nối / tự kết nối lại
// =====================================================================
static void onOnline() {
  s_online = true;
  Serial.printf("[NET] Wi-Fi OK: %s | IP %s | RSSI %d dBm\n",
                WiFi.SSID().c_str(), WiFi.localIP().toString().c_str(), WiFi.RSSI());
  persistCredsIfChanged();
  configTime(NTP_TZ_OFFSET_S, 0, NTP_SERVER_1, NTP_SERVER_2);   // dấu thời gian cho bản tin cảnh báo
  MqttLink::start();
}

static void onOffline() {
  s_online = false;
  Serial.println("[NET] Mat Wi-Fi (bao ve bom van hoat dong binh thuong o Core 1)");
  MqttLink::stop();
}

static void reconnectLogic(uint32_t now) {
  if (s_ssid.length() == 0) return;                              // chưa có cấu hình: chờ Portal
  if (s_connecting) {
    if (now - s_connectStartMs > WIFI_CONNECT_TIMEOUT_MS) {      // hết thời gian chờ
      s_connecting = false; s_attempt++; s_lastAttemptMs = now;
      WiFi.disconnect(false, false);
      Serial.printf("[NET] Ket noi that bai (lan %u)\n", s_attempt);
    }
    return;
  }
  const uint8_t N = sizeof(WIFI_RETRY_BACKOFF_MS) / sizeof(WIFI_RETRY_BACKOFF_MS[0]);
  uint8_t k = (s_attempt == 0) ? 0 : s_attempt - 1;
  if (k >= N) k = N - 1;
  if (s_lastAttemptMs == 0 || now - s_lastAttemptMs >= WIFI_RETRY_BACKOFF_MS[k]) {   // >>> NOTE: giãn cách thử lại
    s_connecting = true; s_connectStartMs = now; s_lastAttemptMs = now;
    WiFi.begin(s_ssid.c_str(), s_pass.c_str());
  }
}

static void netTick() {
  uint32_t now = millis();

  // --- yêu cầu mở Portal từ nút nhấn ---
  if (s_portalReq) { s_portalReq = false; if (!s_portalActive) startPortal(true); }

  // --- phục vụ Portal (không chặn) ---
  if (s_portalActive) portalProcess(now);

  if (WiFi.status() == WL_CONNECTED) {
    if (!s_online) onOnline();
    s_lastOnlineMs = now; s_attempt = 0; s_connecting = false;
    if (now - s_credCheckMs > 5000) { s_credCheckMs = now; persistCredsIfChanged(); }  // bắt cả trường hợp đổi mạng qua Portal
    if (s_portalActive && !s_portalByUser) stopPortal();                                // có mạng lại -> tự đóng Portal
  } else {
    if (s_online) onOffline();
    reconnectLogic(now);                                         // Portal mở (AP+STA) vẫn tiếp tục thử nối mạng
    if (!s_portalActive) {
      bool noCreds  = (s_ssid.length() == 0);
      bool longLoss = (now - s_lastOnlineMs) >= WIFI_PORTAL_AFTER_MS;
      bool cooled   = (s_portalClosedMs == 0) || (now - s_portalClosedMs >= PORTAL_COOLDOWN_MS);
      if ((noCreds || longLoss) && cooled) startPortal(false);                         // >>> NOTE: điều kiện tự mở Portal
    }
  }
  updatePower();
}

// =====================================================================
// Xử lý gói từ Core 1
// =====================================================================
static void handleMsg(const TelemetryMsg &m) {
  s_fsm = m.fsm;
  if (m.fsm != FSM_IDLE) { s_wakeHoldUntilMs = millis(); applyPower(false); }   // bơm hoạt động -> thức ngay
  else updatePower();

  if (m.type == MSG_TELEMETRY) MqttLink::publishTelemetry(m);                  // MQTT QoS 0
  if (m.alert != ALERT_NONE)   MqttLink::publishAlert((AlertCode_t)m.alert);   // MQTT QoS 1 + Retain
  FirebaseLink::onMessage(m);                                                  // Firebase: telemetry/status/ai_result/fault_logs (không chặn)
}

// =====================================================================
// Task_Network_MQTTS
// =====================================================================
void networkTask(void *) {
  s_inbox = xQueueCreate(4, sizeof(Cmd_t));
  WiFi.persistent(false);                              // tránh ghi Flash thừa — cấu hình do ta quản lý qua NVS
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);                        // tự quản lý backoff
  WiFi.setHostname("maybom-esp32");
  loadCreds();
  s_lastOnlineMs = millis();
  Serial.println("[CORE0] Task_Network_MQTTS san sang");

  for (;;) {
    // 1) Gói từ Core 1 (chờ tối đa 20 ms — đồng thời là nhịp quay vòng của tác vụ)
    TelemetryMsg m;
    if (xQueueReceive(g_queueTelemetry, &m, pdMS_TO_TICKS(20)) == pdTRUE) {
      handleMsg(m);
      while (xQueueReceive(g_queueTelemetry, &m, 0) == pdTRUE) handleMsg(m);
    }

    // 2) Lệnh từ xa: ĐÁNH THỨC trước, rồi mới chuyển cho Core 1 (Mục 3.2.2 luồng 3)
    Cmd_t c;
    while (xQueueReceive(s_inbox, &c, 0) == pdTRUE) {
      s_wakeHoldUntilMs = millis() + 5000;             // giữ thức 5 s để Core 1 kịp xử lý
      applyPower(false);
      xQueueSend(g_queueCommand, &c, 0);
    }

    // 3) Wi-Fi / Portal / MQTT
    netTick();
  }
}

}  // namespace NetLink
