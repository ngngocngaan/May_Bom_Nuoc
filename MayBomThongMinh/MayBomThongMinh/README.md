# Firmware ESP32 — Hệ thống giám sát & bảo vệ máy bơm nước thông minh

Firmware bám theo báo cáo *KTGT IoT*: ESP32 chạy FreeRTOS 2 nhân, đọc U/I/P/Q/p, phát hiện **thiếu nước** và **tắc nghẽn** bằng Decision Tree tại biên, bảo vệ bằng máy trạng thái Mealy, giao tiếp **MQTTS**.

## 1. Cấu trúc file

| File | Chức năng |
|---|---|
| `MayBomThongMinh.ino` | **Main**: khởi tạo ngõ ra an toàn, tạo Queue, tạo 2 tác vụ ghim nhân |
| `Config.h` | **Mọi thông số** (chân, hiệu chuẩn, ngưỡng, Wi-Fi, MQTT, năng lượng) |
| `SharedTypes.h` | enum/struct dùng chung, khai báo Queue |
| `Filters.h` | Lọc trung vị + EMA |
| `Sensors.*` | INA219 (I2C), HX710B + MPS20N0040D (bit-bang), YF-S201 (PCNT) |
| `DecisionTree.*`, `DecisionTree_model.h` | Suy luận Decision Tree (cây mặc định / cây huấn luyện) |
| `SystemLogic.*` | Mealy FSM + `Task_Sensor_Protection` (Core 1) |
| `OutputControl.*` | MOSFET GPIO25, LED GPIO26/27, còi GPIO14 |
| `InputControl.*` | E-STOP GPIO32 (ISR), nút GPIO33 |
| `NetworkTask.*` | `Task_Network_MQTTS` (Core 0): Wi-Fi, NVS, Captive Portal, năng lượng |
| `MqttManager.*` | MQTTS, QoS0/QoS1, LWT, Retain, CLEARED |
| `FirebaseManager.*` | Ghi thẳng lên Firebase Realtime Database qua HTTPS (REST): `/history/{ngày}/{timestamp}` và `/logs/{id}` |
| `tools/train_decision_tree.py` | Huấn luyện cây từ CSV → sinh `DecisionTree_model.h` |

## 2. Sơ đồ chân (Mục 3.3.1)

| Chân | Thiết bị | Ghi chú |
|---|---|---|
| GPIO21 / GPIO22 | INA219 SDA / SCL | I2C 400 kHz, địa chỉ 0x40 |
| GPIO16 / GPIO17 | HX710B OUT / SCK | 24 bit + 1 xung = kênh vi sai 10 Hz |
| GPIO18 | YF-S201 (qua phân áp 1k/2k) | PCNT, glitch filter phần cứng |
| GPIO32 | E-STOP | INPUT_PULLUP, ngắt FALLING |
| GPIO33 | Nút chức năng | INPUT_PULLUP |
| GPIO25 | Module MOSFET | HIGH = bơm chạy |
| GPIO26 / GPIO27 | LED xanh / đỏ | qua trở 330 Ω |
| GPIO14 | Buzzer | GPIO14 có thể phát xung ngắn lúc ESP32 vừa reset (đặc tính chip) |

## 3. Cài đặt
1. Arduino IDE → cài board **esp32 by Espressif** (2.0.x hoặc 3.x), chọn *ESP32 Dev Module*.
2. Library Manager: chỉ cần cài **Adafruit INA219** (kèm BusIO). Captive Portal tự viết bằng `WebServer` + `DNSServer` và MQTT dùng esp-mqtt, đều có sẵn trong core ESP32 nên **không cần WiFiManager**.
3. Mở thư mục `MayBomThongMinh` (tên thư mục phải trùng tên `.ino`).
4. Sửa `Config.h` mục **8**: `MQTT_URI`, `MQTT_USER`, `MQTT_PASS`.
5. Nạp, mở Serial 115200. Lần đầu chưa có Wi-Fi: kết nối mạng `MayBom-Setup` (mật khẩu `12345678`) → trình duyệt tự mở trang cấu hình.

## 4. Luồng hoạt động
```
Core 1 (ưu tiên 3, 100 ms):  ISR_ESTOP ─┐
 INA219/HX710B/PCNT → lọc → Decision Tree → Mealy FSM → MOSFET/LED/Còi
        │ Queue_Telemetry                         ▲ Queue_Command
        ▼                                         │
Core 0 (ưu tiên 1): Wi-Fi + NVS + Captive Portal + MQTTS + Modem-Sleep
```
Mất Wi-Fi/Internet **không** ảnh hưởng bảo vệ: vòng Core 1 không gọi hàm mạng nào.

**FSM** (`fsm` trong telemetry): 0 IDLE · 1 STARTING · 2 RUNNING · 3 FAULT_DRY · 4 FAULT_BLOCK · 5 ESTOP_LOCK · 6 FAULT_SENSOR (mở rộng).

**MQTT**: `pump/telemetry` (QoS0) · `pump/alert` (QoS1, Retain; mã DRY_RUN / BLOCKAGE / ESTOP / SENSOR_ERR / CLEARED) · `pump/status` (QoS1, Retain, LWT "offline") · `pump/cmd` (QoS1) nhận `{"cmd":"ON"|"OFF"|"RESET"}`.

**Nút GPIO33**: nhấn nhả < 2 s = RESET lỗi (khi IDLE bật bơm, khi chạy tắt bơm – tắt tính năng này bằng `BTN_SHORT_TOGGLES_PUMP 0`) · giữ ≥ 5 s = mở Captive Portal.

## 5. Bảng "lệnh quan trọng — chỉnh ở đâu"

| Muốn làm | Chỗ chỉnh |
|---|---|
| Đổi chân / mức kích | `Config.h` mục 1 (`PIN_*`, `*_ON_LEVEL`) |
| Hiệu chuẩn áp suất | `PRESS_KPA_PER_COUNT` (bật `DEBUG_SERIAL`, xem `hxRaw`) |
| Hiệu chuẩn lưu lượng | `FLOW_K_HZ_PER_LPM`, `FLOW_CAL_GAIN` |
| Hiệu chuẩn U / I | `CAL_U_GAIN/OFFSET`, `CAL_I_GAIN` (offset dòng/áp suất tự trừ lúc boot; gõ `z` ở Serial khi bơm tắt để làm lại) |
| Độ mượt bộ lọc | `MEDIAN_WINDOW`, `EMA_ALPHA_*` |
| Độ nhạy bảo vệ | `FAULT_CONFIRM_SAMPLES` (×100 ms), `STARTUP_GRACE_MS` |
| Ngưỡng cây mặc định | `TH_FLOW_*`, `TH_PRESS_*`, `TH_CURR_1` |
| Chu kỳ lấy mẫu | `SAMPLE_PERIOD_MS` |
| Chu kỳ gửi telemetry | `TELEMETRY_PERIOD_RUN_MS` / `_IDLE_MS` |
| Lệnh đóng/ngắt bơm | `Output::pumpOn()` / `pumpOff()` trong `OutputControl.cpp` |
| Mẫu nháy LED/còi | `Output::showState()` (mặt nạ 16 bit, 1 bit = 100 ms) |
| Điều kiện mở Captive Portal | `WIFI_PORTAL_AFTER_MS`, `PORTAL_*`, `netTick()` |
| Giãn cách thử nối lại Wi-Fi | `WIFI_RETRY_BACKOFF_MS[]` |
| Xung nhịp / Modem-Sleep | `CPU_FREQ_*`, `WIFI_PS_MODE_*` |
| Firebase (URL, khóa, chu kỳ ghi, bật/tắt) | `Config.h` mục 8b (`FIREBASE_*`) |
| Bảo mật TLS | `MQTT_TLS_VERIFY_MODE` (0 thử nghiệm → **1 khi nộp/triển khai**, dán CA gốc) |

## 6. Huấn luyện Decision Tree (quan trọng)
Các ngưỡng mặc định chỉ là **ví dụ**, phải thay bằng dữ liệu thật của mô hình bơm:
1. `DATA_LOG_MODE 1` → nạp → chạy bơm, gõ `0` (bình thường) / `1` (thiếu nước: rút ống hút) / `2` (tắc: bóp van đầu ra) trong Serial; lưu đầu ra CSV (`u,i,p,q,pr,label`). Ở chế độ này bảo vệ ML tắt, E-STOP vẫn hoạt động.
2. `python3 tools/train_decision_tree.py du_lieu.csv` (cần scikit-learn, pandas) → in độ chính xác, ma trận nhầm lẫn, ghi `DecisionTree_model.h`.
3. `DT_USE_TRAINED_MODEL 1`, `DATA_LOG_MODE 0` → nạp lại.

## 7. Lưu ý kỹ thuật & điểm bổ sung ngoài báo cáo
- **QoS 1**: PubSubClient không publish được QoS 1 nên dùng `esp-mqtt` (task nội bộ đặt ưu tiên 2 < 3 của tác vụ bảo vệ; không ghim nhân được trong Arduino).
- **Mở rộng**: trạng thái `FAULT_SENSOR` (mất INA219/HX710B khi bơm chạy → ngắt bơm); `STARTING --OFF--> IDLE`; từ chối ON khi E-STOP đang nhấn hoặc đang khóa lỗi. Tắt phần cảm biến bằng `ENABLE_SENSOR_FAULT 0`.
- **E-STOP**: nên dùng nút loại thường đóng (NC) nối ngược logic nếu muốn an toàn khi đứt dây; code hiện theo báo cáo (nhấn = nối GND).
- **Lưu lượng**: ở Ts = 100 ms, 1 xung YF-S201 ≈ 1.33 L/phút nên Q dao động theo bậc; bộ lọc trung vị + EMA làm mượt.
- **INA219** đo U ở phía tải: khi MOSFET ngắt, U vẫn ≈ 12 V (không có dòng). FSM chỉ dùng số liệu khi RUNNING.
- **Captive Portal**: khi mở do mất mạng, Portal chạy song song với việc tự nối lại mạng cũ (AP+STA); tự đóng khi có mạng, hoặc sau `PORTAL_TIMEOUT_S` (180 s). Mật khẩu mới chỉ được ghi vào NVS sau khi kết nối thành công; nhập sai thì quay về cấu hình cũ.
- `esp_pm_configure()` không dùng vì thường chưa bật `CONFIG_PM_ENABLE` trong Arduino; thay bằng `setCpuFrequencyMhz()` + `WiFi.setSleep()`.
- Code đã kiểm tra cú pháp/biên dịch với stub và test logic lọc, cây, script huấn luyện trên máy chủ; **chưa chạy trên phần cứng thật** — cần kiểm tra thực tế (đặc biệt hiệu chuẩn HX710B, ngưỡng cây, thời gian đáp ứng E-STOP < 50 ms).

## 8. Firebase (cây `pump_system/device_01`)
Điền `FIREBASE_DB_URL` (chép đúng từ Firebase Console) và `FIREBASE_AUTH` (nếu Rules yêu cầu) trong `Config.h` mục 8b. Tắt bằng `FIREBASE_ENABLE 0`.

| Nhánh | Hướng | Nội dung ESP32 |
|---|---|---|
| `telemetry` | ESP32 → | `current_a`, `voltage_v`, `flow_lpm`, `pressure_kpa`, `vibration_rms`, `timestamp` |
| `status` | ESP32 → | `state` (STOP/RUN/WARNING/FAULT), `pump_on`, `estop_active`, `last_seen` |
| `ai_result` | ESP32 → | `predicted_class` (-1/0/1/2), `predicted_label` (NO_DATA/NORMAL/INLET_STARVATION/OUTLET_RESTRICTION), `timestamp` |
| `fault_logs/<push_id>` | ESP32 → | `code`, `message`, `timestamp` (INLET_STARVATION, OUTLET_RESTRICTION, ESTOP, SENSOR_ERR) |
| `control` | ← Web | `request_id`, `requested_command` (NONE/START/STOP/RESET_FAULT), `requested_mode`, `requested_at` |
| `control/ack` | ESP32 → | `result` (ACCEPTED → EXECUTED/REJECTED), `message`, `timestamp` |

- Ba nhánh telemetry/status/ai_result cập nhật bằng **một** yêu cầu PATCH mỗi 5 s (chạy) / 10 s (nghỉ), và cập nhật ngay khi FSM đổi trạng thái. `last_seen` được ghi cùng nhịp: Web nên coi OFFLINE nếu quá ~30 s.
- Mọi `timestamp` là giờ máy chủ Firebase (Unix ms) nên không cần NTP; riêng `fault_logs` dùng giờ NTP lúc xảy ra nếu có.
- **Điều khiển**: ESP32 hỏi `control` mỗi 2 s. Chỉ thi hành khi `request_id` **mới** (chống lặp). Lệnh còn tồn trong DB lúc ESP32 khởi động bị **bỏ qua**. Lệnh được chuyển vào FSM như lệnh MQTT; nếu FSM không thực hiện được (E-STOP, đang khóa lỗi, cảm biến lỗi) trong 2.5 s thì ack = REJECTED.
- `requested_mode` (AUTO/MANUAL) hiện chỉ được ghi nhận trong ack; chưa thay đổi hành vi bảo vệ.
- `vibration_rms`: hệ thống chưa có MPU6050 nên ghi 0.0 (hoặc tắt bằng `FIREBASE_WRITE_VIBRATION 0`).
- Mất mạng: chỉ giữ bản telemetry/status **mới nhất**; cảnh báo chờ trong hàng đợi RAM nhỏ (mất khi reset).
- Rules cần cho phép ghi các nhánh trên (ESP32 dùng `FIREBASE_AUTH` hoặc Rules mở khi thử nghiệm). `FIREBASE_AUTH` là bí mật, đừng đưa lên GitHub.
- Nếu Web Dashboard cũng ghi các nhánh ESP32-ghi ở trên thì chỉ để một bên ghi.
