/*
 * FirebaseManager.h — Đồng bộ ESP32 <-> Firebase Realtime Database (REST/HTTPS)
 *
 * Cây dữ liệu: /pump_system/device_01/...
 *   ai_result   (ESP32 ghi)  predicted_class, predicted_label, timestamp
 *   telemetry   (ESP32 ghi)  current_a, voltage_v, flow_lpm, pressure_kpa, vibration_rms, timestamp
 *   status      (ESP32 ghi)  state, pump_on, estop_active, last_seen
 *   fault_logs  (ESP32 ghi)  <push_id>/{code, message, timestamp}
 *   control     (Web ghi)    request_id, requested_command, requested_mode, requested_at
 *   control/ack (ESP32 ghi)  result (ACCEPTED/EXECUTED/REJECTED), message, timestamp
 *
 * Chạy trong tác vụ riêng (Core 0, ưu tiên thấp) nên KHÔNG ảnh hưởng vòng bảo vệ ở Core 1.
 * Mọi "timestamp" dùng giờ máy chủ Firebase ({".sv":"timestamp"}, đơn vị Unix ms) nên không phụ thuộc NTP.
 * Tắt toàn bộ bằng FIREBASE_ENABLE 0 trong Config.h.
 */
#pragma once
#include "SharedTypes.h"

namespace FirebaseLink {
  void begin();                              // tạo tác vụ (gọi 1 lần ở setup)
  void onMessage(const TelemetryMsg &m);     // Core 0 gọi cho MỌI gói từ Core 1 (không chặn)
}
