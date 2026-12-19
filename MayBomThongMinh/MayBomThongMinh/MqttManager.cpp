/*
 * MqttManager.cpp
 *
 * BẢNG TOPIC (Bảng 3.6)
 *  pump/telemetry  ESP32->Web   QoS0  Retain=false  {"u":12.1,"i":1.55,"p":18.8,"q":7.4,"pr":18.2,"fsm":2,"ml":0}
 *  pump/alert      ESP32->Web   QoS1  Retain=true   {"code":"DRY_RUN","msg":"...","ts":...} | {"code":"CLEARED","msg":"He thong an toan"}
 *  pump/status     ESP32->Broker QoS1 Retain=true   "online"  (LWT: "offline")
 *  pump/cmd        Web->ESP32   QoS1  Retain=false  {"cmd":"ON"} | {"cmd":"OFF"} | {"cmd":"RESET"}
 *
 * Mọi lệnh publish dùng esp_mqtt_client_enqueue() (KHÔNG chặn). Task nội bộ của esp-mqtt có ưu tiên
 * THẤP HƠN Task_Sensor_Protection nên không thể làm trễ vòng lặp bảo vệ.
 */
#include "MqttManager.h"
#include "Config.h"
#include "NetworkTask.h"
#include "SystemLogic.h"
#include "mqtt_client.h"
#include "esp_idf_version.h"
#include <time.h>

#if MQTT_TLS_VERIFY_MODE == 2
  #if __has_include("esp_crt_bundle.h")
    #include "esp_crt_bundle.h"
  #else
    #error "Ban Arduino-ESP32 nay khong co esp_crt_bundle.h: dung MQTT_TLS_VERIFY_MODE 0 hoac 1"
  #endif
#endif

namespace MqttLink {

static esp_mqtt_client_handle_t s_client = nullptr;
static volatile bool s_connected = false;
static bool s_started = false;
static char s_clientId[40];

bool connected() { return s_connected; }

static uint32_t epochNow() {
  time_t t = time(nullptr);
  return (t > 1700000000) ? (uint32_t)t : 0;              // 0 nếu chưa đồng bộ NTP
}

// ---------------------------------------------------------------------
// Xuất bản (không chặn). store=true: nếu đang mất kết nối thì giữ trong outbox và gửi khi kết nối lại
// ---------------------------------------------------------------------
static void pub(const char *topic, const char *payload, int qos, bool retain, bool store) {
  if (!s_client) return;
  esp_mqtt_client_enqueue(s_client, topic, payload, 0, qos, retain ? 1 : 0, store);
}

void publishTelemetry(const TelemetryMsg &m) {
  if (!s_connected) return;                                // telemetry không cần lưu khi offline
  char buf[160];
  snprintf(buf, sizeof buf,
           "{\"u\":%.2f,\"i\":%.2f,\"p\":%.1f,\"q\":%.2f,\"pr\":%.2f,\"fsm\":%u,\"ml\":%u}",
           m.d.u, m.d.i, m.d.p, m.d.q, m.d.pr, m.fsm, m.ml);
  pub(TOPIC_TELEMETRY, buf, QOS_TELEMETRY, false, false);  // >>> NOTE: QoS0, Retain=false
}

void publishAlert(AlertCode_t code) {
  char buf[140];
  switch (code) {
    case ALERT_DRY_RUN:
      snprintf(buf, sizeof buf, "{\"code\":\"DRY_RUN\",\"msg\":\"Thieu nuoc dau vao\",\"ts\":%lu}", (unsigned long)epochNow()); break;
    case ALERT_BLOCKAGE:
      snprintf(buf, sizeof buf, "{\"code\":\"BLOCKAGE\",\"msg\":\"Tac nghen dau ra\",\"ts\":%lu}", (unsigned long)epochNow()); break;
    case ALERT_ESTOP:
      snprintf(buf, sizeof buf, "{\"code\":\"ESTOP\",\"msg\":\"Dung khan cap E-STOP\",\"ts\":%lu}", (unsigned long)epochNow()); break;
    case ALERT_SENSOR:
      snprintf(buf, sizeof buf, "{\"code\":\"SENSOR_ERR\",\"msg\":\"Loi cam bien\",\"ts\":%lu}", (unsigned long)epochNow()); break;
    case ALERT_CLEARED:
      snprintf(buf, sizeof buf, "{\"code\":\"CLEARED\",\"msg\":\"He thong an toan\"}"); break;
    default: return;
  }
  pub(TOPIC_ALERT, buf, QOS_ALERT, true, true);            // >>> NOTE: QoS1 + Retain=true (CLEARED cũng Retain để ghi đè cảnh báo cũ)
}

// ---------------------------------------------------------------------
// Lệnh nhận từ pump/cmd
// ---------------------------------------------------------------------
static Cmd_t parseCmd(const char *data, int len) {
  char buf[64];
  int n = len < 63 ? len : 63;
  for (int k = 0; k < n; k++) buf[k] = (char)toupper((unsigned char)data[k]);
  buf[n] = 0;
  if (strstr(buf, "\"RESET\"") || !strcmp(buf, "RESET")) return CMD_RESET;   // kiểm tra RESET/OFF trước ON
  if (strstr(buf, "\"OFF\"")   || !strcmp(buf, "OFF"))   return CMD_OFF;
  if (strstr(buf, "\"ON\"")    || !strcmp(buf, "ON"))    return CMD_ON;
  return CMD_NONE;
}

// ---------------------------------------------------------------------
// Sự kiện esp-mqtt (chạy trong task nội bộ của thư viện)
// ---------------------------------------------------------------------
static void onEvent(void *, esp_event_base_t, int32_t id, void *data) {
  esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
  switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
      s_connected = true;
      Serial.println("[MQTT] Da ket noi broker (TLS)");
      pub(TOPIC_STATUS, "online", QOS_STATUS, true, true);                      // >>> NOTE: "online" (Retain) — LWT sẽ ghi đè "offline"
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
      esp_mqtt_client_subscribe_single(s_client, TOPIC_CMD, QOS_CMD);           // nhận lệnh QoS1
#else
      esp_mqtt_client_subscribe(s_client, TOPIC_CMD, QOS_CMD);
#endif
      // Đồng bộ trạng thái cảnh báo hiện hành (xóa cảnh báo cũ còn tồn đọng trên Broker sau khi khởi động lại)
      AlertCode_t cur = Logic::currentAlert();
      publishAlert(cur == ALERT_NONE ? ALERT_CLEARED : cur);
      break;
    }
    case MQTT_EVENT_DISCONNECTED:
      s_connected = false;
      Serial.println("[MQTT] Mat ket noi (esp-mqtt se tu ket noi lai)");
      break;
    case MQTT_EVENT_DATA: {
      bool whole = (e->current_data_offset == 0 && e->data_len == e->total_data_len);
      bool isCmd = (e->topic_len == (int)strlen(TOPIC_CMD) && strncmp(e->topic, TOPIC_CMD, e->topic_len) == 0);
      if (whole && isCmd) {
        Cmd_t c = parseCmd(e->data, e->data_len);
        if (c != CMD_NONE) {
          Serial.printf("[MQTT] Lenh: %s\n", c == CMD_ON ? "ON" : c == CMD_OFF ? "OFF" : "RESET");
          NetLink::submitRemoteCommand(c);                                       // Core 0 đánh thức rồi chuyển sang Core 1
        }
      }
      break;
    }
    case MQTT_EVENT_ERROR:
      Serial.println("[MQTT] Loi (kiem tra URI/tai khoan/chung chi TLS)");
      break;
    default: break;
  }
}

// ---------------------------------------------------------------------
// Tạo client
// ---------------------------------------------------------------------
static bool createClient() {
  snprintf(s_clientId, sizeof s_clientId, "%s%06X", MQTT_CLIENT_ID_PREFIX, (unsigned)((ESP.getEfuseMac() >> 24) & 0xFFFFFF));

  esp_mqtt_client_config_t cfg = {};
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
  cfg.broker.address.uri                    = MQTT_URI;
  cfg.credentials.username                  = MQTT_USER;
  cfg.credentials.client_id                 = s_clientId;
  cfg.credentials.authentication.password   = MQTT_PASS;
  cfg.session.last_will.topic               = TOPIC_STATUS;        // >>> NOTE: LWT — Broker tự phát "offline" khi mất điện/đứt mạng
  cfg.session.last_will.msg                 = "offline";
  cfg.session.last_will.qos                 = QOS_STATUS;
  cfg.session.last_will.retain              = 1;
  cfg.session.keepalive                     = MQTT_KEEPALIVE_S;
  cfg.network.reconnect_timeout_ms          = MQTT_RECONNECT_MS;
  cfg.task.priority                         = TASK_PRIO_MQTT_LIB;  // thấp hơn tác vụ bảo vệ
  cfg.task.stack_size                       = 6144;
  #if MQTT_TLS_VERIFY_MODE == 1
  cfg.broker.verification.certificate       = MQTT_ROOT_CA_PEM;
  #elif MQTT_TLS_VERIFY_MODE == 2
  cfg.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
  #endif
#else
  cfg.uri                  = MQTT_URI;
  cfg.username             = MQTT_USER;
  cfg.client_id            = s_clientId;
  cfg.password             = MQTT_PASS;
  cfg.lwt_topic            = TOPIC_STATUS;
  cfg.lwt_msg              = "offline";
  cfg.lwt_qos              = QOS_STATUS;
  cfg.lwt_retain           = 1;
  cfg.keepalive            = MQTT_KEEPALIVE_S;
  cfg.reconnect_timeout_ms = MQTT_RECONNECT_MS;
  cfg.task_prio            = TASK_PRIO_MQTT_LIB;
  cfg.task_stack           = 6144;
  #if MQTT_TLS_VERIFY_MODE == 1
  cfg.cert_pem             = MQTT_ROOT_CA_PEM;
  #elif MQTT_TLS_VERIFY_MODE == 2
  cfg.crt_bundle_attach    = esp_crt_bundle_attach;
  #endif
#endif
#if MQTT_TLS_VERIFY_MODE == 0
  Serial.println("[MQTT] CANH BAO: MQTT_TLS_VERIFY_MODE=0 -> khong xac thuc chung chi server (chi nen dung khi thu nghiem)");
#endif

  s_client = esp_mqtt_client_init(&cfg);
  if (!s_client) { Serial.println("[MQTT] Khong tao duoc client"); return false; }
  esp_mqtt_client_register_event(s_client, (esp_mqtt_event_id_t)ESP_EVENT_ANY_ID, onEvent, nullptr);
  return true;
}

void start() {
  if (!s_client && !createClient()) return;
  if (s_started) return;
  if (esp_mqtt_client_start(s_client) == ESP_OK) { s_started = true; Serial.printf("[MQTT] Ket noi %s ...\n", MQTT_URI); }
}

void stop() {
  s_connected = false;
  if (s_client && s_started) { esp_mqtt_client_stop(s_client); s_started = false; }
}

}  // namespace MqttLink
