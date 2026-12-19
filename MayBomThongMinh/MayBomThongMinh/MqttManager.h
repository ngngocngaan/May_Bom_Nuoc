/*
 * MqttManager.h — MQTTS hai chiều (Mục 2.3.2, Bảng 3.6)
 *   - TLS (cổng 8883), QoS 0 cho telemetry, QoS 1 cho cảnh báo/lệnh
 *   - LWT "offline", Retain cho status/alert, bản tin CLEARED khi hết lỗi
 * Dùng esp-mqtt (có sẵn trong Arduino-ESP32) vì PubSubClient KHÔNG hỗ trợ publish QoS 1.
 */
#pragma once
#include "SharedTypes.h"

namespace MqttLink {
  void start();                                   // tạo client (lần đầu) và kết nối
  void stop();
  bool connected();
  void publishTelemetry(const TelemetryMsg &m);   // pump/telemetry  QoS0  Retain=false
  void publishAlert(AlertCode_t code);            // pump/alert      QoS1  Retain=true
}
