/*
 * NetworkTask.h — Task_Network_MQTTS (Core 0, ưu tiên thấp)  (Mục 2.3.3, 3.2.2, 3.3.2-4)
 *   - Đọc/ghi cấu hình Wi-Fi trong Flash NVS (Preferences)
 *   - Tự kết nối lại theo chu kỳ giãn cách, KHÔNG xóa cấu hình cũ
 *   - Captive Portal tự viết (WebServer + DNSServer có sẵn trong core ESP32) chạy KHÔNG CHẶN
 *   - Nhận gói từ Queue_Telemetry -> MQTT ; nhận lệnh MQTT -> Queue_Command
 *   - Quản lý năng lượng: IDLE = hạ xung nhịp + Modem-Sleep
 * (Đặt tên NetLink vì Arduino-ESP32 3.x đã có sẵn đối tượng "Network".)
 */
#pragma once
#include "SharedTypes.h"

namespace NetLink {
  void networkTask(void *arg);          // thân tác vụ, tạo ở file .ino (Core 0)
  void requestPortal();                 // Core 1 gọi (giữ nút >= 5 s) -> Core 0 mở Captive Portal
  void submitRemoteCommand(Cmd_t c);    // task MQTT gọi: đưa lệnh vào hộp thư, Core 0 đánh thức rồi chuyển cho Core 1
  bool online();                        // đang có Wi-Fi
}
