/*
 * FirebaseManager.cpp
 *
 * Dùng HTTPClient + WiFiClientSecure có sẵn trong core ESP32 (không cần thư viện Firebase).
 * REST: PUT ghi đè nút • PATCH cập nhật nhiều nhánh con • POST thêm nút con (push id) • GET đọc.
 *
 * LUỒNG:
 *  - Mỗi FIREBASE_PERIOD_*_MS: 1 yêu cầu PATCH cập nhật cùng lúc telemetry + status + ai_result.
 *    Khi FSM đổi trạng thái: cập nhật NGAY. Mất mạng: chỉ giữ bản MỚI NHẤT (không cần bù số liệu cũ).
 *  - Cảnh báo -> POST fault_logs (hàng đợi, gửi bù khi có mạng).
 *  - Mỗi FIREBASE_POLL_CONTROL_MS: GET control; nếu request_id MỚI -> thi hành lệnh rồi ghi control/ack.
 *    + Lệnh tồn đọng lúc khởi động bị BỎ QUA (tránh tự chạy bơm khi cấp điện lại).
 */
#include "FirebaseManager.h"
#include "Config.h"

#if FIREBASE_ENABLE

#include "NetworkTask.h"
#include "InputControl.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <sys/time.h>

namespace FirebaseLink {

// ---- dữ liệu chia sẻ giữa task mạng (Core 0) và Task_Firebase (cùng Core 0 nhưng khác tác vụ) ----
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static TelemetryMsg s_snap = {};
static volatile bool s_snapDirty = false;
static volatile bool s_snapUrgent = false;           // có chuyển trạng thái -> gửi ngay
static volatile uint8_t s_fsm = FSM_IDLE;
static uint32_t s_lastSnapMs = 0;

struct FaultRec { uint64_t tsMs; uint8_t alert; };
static QueueHandle_t s_qFault = nullptr;

static uint64_t epochMs() {
  struct timeval tv; gettimeofday(&tv, nullptr);
  return (tv.tv_sec > 1700000000) ? (uint64_t)tv.tv_sec * 1000ULL + tv.tv_usec / 1000 : 0;   // 0 nếu chưa có NTP
}

void onMessage(const TelemetryMsg &m) {
  uint32_t period = (m.fsm == FSM_IDLE) ? FIREBASE_PERIOD_IDLE_MS : FIREBASE_PERIOD_RUN_MS;
  bool event = (m.type == MSG_EVENT);
  s_fsm = m.fsm;
  uint32_t now = millis();
  if (event || (period && (now - s_lastSnapMs) >= period)) {      // >>> NOTE: giới hạn tần suất (tiết kiệm quota)
    portENTER_CRITICAL(&s_mux);
    s_snap = m;
    s_snapDirty = true;
    if (event) s_snapUrgent = true;
    portEXIT_CRITICAL(&s_mux);
    s_lastSnapMs = now;
  }
  if (m.alert != ALERT_NONE && m.alert != ALERT_CLEARED && s_qFault) {   // CLEARED không phải sự cố -> không ghi fault_logs
    FaultRec r = { epochMs(), m.alert };
    if (xQueueSend(s_qFault, &r, 0) != pdTRUE) { FaultRec d; xQueueReceive(s_qFault, &d, 0); xQueueSend(s_qFault, &r, 0); }
  }
}

// ---------------------------------------------------------------------
// HTTP
// ---------------------------------------------------------------------
static WiFiClientSecure s_client;
static HTTPClient s_http;

static String url(const String &path) {
  String u = String(FIREBASE_DB_URL) + path + ".json";
  if (strlen(FIREBASE_AUTH)) u += String("?auth=") + FIREBASE_AUTH;   // >>> NOTE: khóa/token xác thực (để trống nếu Rules cho phép)
  return u;
}

// method: "GET" | "PUT" | "PATCH" | "POST". Trả true nếu HTTP 2xx; resp (nếu có) nhận nội dung.
static bool req(const char *method, const String &path, const char *body, String *resp = nullptr) {
  s_http.setTimeout(8000);
  s_http.setReuse(true);                                           // giữ kết nối TLS -> tránh bắt tay lại mỗi lần
  if (!s_http.begin(s_client, url(path))) return false;
  s_http.addHeader("Content-Type", "application/json");
  int code = body ? s_http.sendRequest(method, (uint8_t *)body, strlen(body)) : s_http.sendRequest(method);
  if (resp && code >= 200 && code < 300) *resp = s_http.getString();
  s_http.end();
  if (code < 200 || code >= 300) {
    Serial.printf("[FB] %s %s -> HTTP %d\n", method, path.c_str(), code);
    return false;
  }
  return true;
}

#define TS_SERVER "{\".sv\":\"timestamp\"}"                        // Firebase tự điền Unix ms

// ---------------------------------------------------------------------
// Ánh xạ sang từ vựng của cây dữ liệu
// ---------------------------------------------------------------------
static const char *stateText(const TelemetryMsg &m) {
  switch (m.fsm) {
    case FSM_IDLE:     return "STOP";
    case FSM_STARTING: return "RUN";
    case FSM_RUNNING:  return (m.ml != STATE_NORMAL) ? "WARNING" : "RUN";   // ML nghi ngờ nhưng chưa đủ mẫu xác nhận
    default:           return "FAULT";                                      // FAULT_DRY/BLOCK, ESTOP_LOCK, FAULT_SENSOR
  }
}
static const char *labelText(const TelemetryMsg &m) {
  if (!m.d.valid) return "NO_DATA";
  switch (m.ml) { case STATE_DRY_RUN: return "INLET_STARVATION"; case STATE_BLOCKAGE: return "OUTLET_RESTRICTION"; default: return "NORMAL"; }
}
static int classCode(const TelemetryMsg &m) { return m.d.valid ? (int)m.ml : -1; }

// ---------------------------------------------------------------------
// Ghi telemetry + status + ai_result (1 yêu cầu PATCH)
// ---------------------------------------------------------------------
static bool sendSnapshot(const TelemetryMsg &m) {
  char vib[48] = "";
#if FIREBASE_WRITE_VIBRATION
  // >>> NOTE: hệ thống hiện KHÔNG có MPU6050 -> ghi 0.0 để đủ cấu trúc cây. Có cảm biến thì thay giá trị ở đây.
  snprintf(vib, sizeof vib, "\"vibration_rms\":%.3f,", FIREBASE_VIBRATION_VALUE);
#endif
  bool pumpOn = (m.fsm == FSM_STARTING || m.fsm == FSM_RUNNING);
  char body[640];
  snprintf(body, sizeof body,
    "{\"telemetry\":{\"current_a\":%.3f,\"voltage_v\":%.2f,\"flow_lpm\":%.2f,\"pressure_kpa\":%.2f,%s\"timestamp\":" TS_SERVER "},"
    "\"status\":{\"state\":\"%s\",\"pump_on\":%s,\"estop_active\":%s,\"last_seen\":" TS_SERVER "},"
    "\"ai_result\":{\"predicted_class\":%d,\"predicted_label\":\"%s\",\"timestamp\":" TS_SERVER "}}",
    m.d.i, m.d.u, m.d.q, m.d.pr, vib,
    stateText(m), pumpOn ? "true" : "false", InputControl::estopPressed() ? "true" : "false",
    classCode(m), labelText(m));
  return req("PATCH", FIREBASE_DEVICE_PATH, body);                 // >>> NOTE: /pump_system/device_01
}

// ---------------------------------------------------------------------
// fault_logs/<push_id>
// ---------------------------------------------------------------------
static bool sendFault(const FaultRec &r) {
  const char *code = "", *msg = "";
  switch (r.alert) {
    case ALERT_DRY_RUN:  code = "INLET_STARVATION";   msg = "Phát hiện thiếu nước đầu vào, tự động ngắt bơm"; break;
    case ALERT_BLOCKAGE: code = "OUTLET_RESTRICTION"; msg = "Phát hiện tắc nghẽn đầu ra, tự động ngắt bơm"; break;
    case ALERT_ESTOP:    code = "ESTOP";              msg = "Nút dừng khẩn cấp E-STOP được nhấn, bơm bị ngắt"; break;
    case ALERT_SENSOR:   code = "SENSOR_ERR";         msg = "Mất tín hiệu cảm biến, tự động ngắt bơm"; break;
    default: return true;
  }
  char ts[40];
  if (r.tsMs) snprintf(ts, sizeof ts, "%llu", (unsigned long long)r.tsMs); else strcpy(ts, TS_SERVER);   // giờ lúc xảy ra nếu có NTP
  char body[260];
  snprintf(body, sizeof body, "{\"code\":\"%s\",\"message\":\"%s\",\"timestamp\":%s}", code, msg, ts);
  return req("POST", String(FIREBASE_DEVICE_PATH) + "/fault_logs", body);      // >>> NOTE: POST -> Firebase sinh <push_id>
}

// ---------------------------------------------------------------------
// control / ack
// ---------------------------------------------------------------------
static bool jsonStr(const String &js, const char *key, char *out, size_t n) {   // lấy "key":"value" (chuỗi đơn giản)
  String k = String("\"") + key + "\":\"";
  int p = js.indexOf(k);
  if (p < 0) { out[0] = 0; return false; }
  p += k.length();
  int q = js.indexOf('"', p);
  if (q < 0) { out[0] = 0; return false; }
  size_t len = (size_t)(q - p); if (len >= n) len = n - 1;
  memcpy(out, js.c_str() + p, len); out[len] = 0;
  return true;
}

static void writeAck(const char *result, const char *message) {
  char body[200];
  snprintf(body, sizeof body, "{\"result\":\"%s\",\"message\":\"%s\",\"timestamp\":" TS_SERVER "}", result, message);
  req("PUT", String(FIREBASE_DEVICE_PATH) + "/control/ack", body);             // >>> NOTE: phản hồi thực thi cho Web
}

struct Pending { bool active; Cmd_t cmd; uint32_t deadline; };
static Pending s_pend = {false, CMD_NONE, 0};
static char s_lastReqId[40] = "";
static bool s_baselineDone = false;                                           // đã ghi nhớ request_id tồn đọng lúc khởi động

static bool satisfied(Cmd_t c, uint8_t fsm) {
  if (c == CMD_ON)  return fsm == FSM_STARTING || fsm == FSM_RUNNING;
  return fsm == FSM_IDLE;                                                      // OFF / RESET -> về IDLE
}

static void pollControl() {
  String js;
  if (!req("GET", String(FIREBASE_DEVICE_PATH) + "/control", nullptr, &js)) return;
  char id[40], cmd[24], mode[16];
  jsonStr(js, "request_id", id, sizeof id);
  jsonStr(js, "requested_command", cmd, sizeof cmd);
  jsonStr(js, "requested_mode", mode, sizeof mode);

  if (!s_baselineDone) {                                                       // >>> NOTE: bỏ qua lệnh cũ còn trong DB lúc khởi động
    strncpy(s_lastReqId, id, sizeof s_lastReqId - 1);
    s_baselineDone = true;
    return;
  }
  if (!id[0] || !strcmp(id, s_lastReqId)) return;                              // không có lệnh mới (chống lặp theo request_id)
  strncpy(s_lastReqId, id, sizeof s_lastReqId - 1);

  Cmd_t c = CMD_NONE;
  if      (!strcmp(cmd, "START"))       c = CMD_ON;
  else if (!strcmp(cmd, "STOP"))        c = CMD_OFF;
  else if (!strcmp(cmd, "RESET_FAULT")) c = CMD_RESET;
  else if (!strcmp(cmd, "NONE"))        return;
  if (c == CMD_NONE) { writeAck("REJECTED", "Lệnh không hợp lệ"); return; }

  Serial.printf("[FB] Lenh moi %s (mode %s) id=%s\n", cmd, mode, id);
  char msg[80]; snprintf(msg, sizeof msg, "Đã nhận lệnh %s (chế độ %s)", cmd, mode[0] ? mode : "AUTO");
  writeAck("ACCEPTED", msg);
  NetLink::submitRemoteCommand(c);                                             // đánh thức + chuyển sang Core 1 (FSM quyết định)
  s_pend = { true, c, (uint32_t)(millis() + FIREBASE_ACK_TIMEOUT_MS) };
}

static void checkPending() {
  if (!s_pend.active) return;
  if (satisfied(s_pend.cmd, s_fsm)) { writeAck("EXECUTED", "Đã thực thi"); s_pend.active = false; }
  else if ((int32_t)(millis() - s_pend.deadline) > 0) {
    writeAck("REJECTED", "Không thực hiện được (E-STOP đang nhấn, đang khóa lỗi hoặc cảm biến lỗi)");
    s_pend.active = false;
  }
}

// ---------------------------------------------------------------------
// Task_Firebase (Core 0, ưu tiên thấp)
// ---------------------------------------------------------------------
static void firebaseTask(void *) {
#if FIREBASE_TLS_VERIFY
  s_client.setCACert(FIREBASE_ROOT_CA_PEM);
#else
  s_client.setInsecure();                                                      // chỉ mã hóa, không xác thực server (thử nghiệm)
  Serial.println("[FB] CANH BAO: FIREBASE_TLS_VERIFY=0 -> khong xac thuc chung chi server");
#endif
  uint32_t retryAt = 0, nextPoll = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(250));
    if (WiFi.status() != WL_CONNECTED) continue;
    uint32_t now = millis();
    if ((int32_t)(now - retryAt) < 0) continue;

    checkPending();

    FaultRec fr;                                                               // 1) cảnh báo trước
    if (xQueuePeek(s_qFault, &fr, 0) == pdTRUE) {
      if (sendFault(fr)) xQueueReceive(s_qFault, &fr, 0); else { retryAt = millis() + FIREBASE_RETRY_MS; continue; }
    }
    if (s_snapDirty) {                                                         // 2) bản chụp mới nhất
      TelemetryMsg m;
      portENTER_CRITICAL(&s_mux); m = s_snap; s_snapDirty = false; s_snapUrgent = false; portEXIT_CRITICAL(&s_mux);
      if (!sendSnapshot(m)) {
        portENTER_CRITICAL(&s_mux); if (!s_snapDirty) { s_snap = m; s_snapDirty = true; } portEXIT_CRITICAL(&s_mux);
        retryAt = millis() + FIREBASE_RETRY_MS; continue;
      }
    }
    if ((int32_t)(millis() - nextPoll) >= 0) {                                 // 3) hỏi lệnh điều khiển
      nextPoll = millis() + FIREBASE_POLL_CONTROL_MS;
      pollControl();
    }
  }
}

void begin() {
  s_qFault = xQueueCreate(FIREBASE_QUEUE_FAULT_LEN, sizeof(FaultRec));
  xTaskCreatePinnedToCore(firebaseTask, "Task_Firebase", TASK_STACK_FIREBASE, nullptr,
                          TASK_PRIO_FIREBASE, nullptr, TASK_CORE_NETWORK);
}

}  // namespace FirebaseLink

#else  // FIREBASE_ENABLE == 0

namespace FirebaseLink {
void begin() {}
void onMessage(const TelemetryMsg &) {}
}

#endif
