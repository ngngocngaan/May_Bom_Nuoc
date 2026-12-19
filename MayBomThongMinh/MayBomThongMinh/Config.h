/*
 * =====================================================================
 *  Config.h  —  TOÀN BỘ THÔNG SỐ CẤU HÌNH CỦA HỆ THỐNG
 *  Đề tài: Hệ thống giám sát, phát hiện sự cố và bảo vệ máy bơm nước thông minh
 *  Vi điều khiển: ESP32 DevKit V1 (FreeRTOS 2 nhân)
 * =====================================================================
 *  Muốn chỉnh gì thì chỉnh Ở ĐÂY, không cần sửa các file .cpp.
 *
 *  BẢNG TRA NHANH "CẦN CHỈNH GÌ":
 *   - Đổi chân kết nối ............................ Mục 1
 *   - Đổi mức kích MOSFET / còi / LED ............. Mục 1 (xxx_ON_LEVEL)
 *   - Hiệu chuẩn điện áp / dòng / áp suất / lưu lượng .. Mục 2
 *   - Độ mạnh bộ lọc (trung vị + EMA) ............. Mục 3
 *   - Ngưỡng Decision Tree (khi chưa huấn luyện) .. Mục 4
 *   - Số mẫu xác nhận lỗi, thời gian khởi động .... Mục 5
 *   - Thu thập dữ liệu để huấn luyện ML ........... Mục 5 (DATA_LOG_MODE)
 *   - Ưu tiên / nhân / stack các tác vụ ........... Mục 6
 *   - Wi-Fi, Captive Portal ....................... Mục 7
 *   - Broker MQTT, tài khoản, topic ............... Mục 8
 *   - Firebase (URL, khóa, chu kỳ ghi) ............ Mục 8b
 *   - Tiết kiệm năng lượng (xung nhịp, Modem-Sleep) Mục 9
 *   - In log ra Serial ............................ Mục 10
 * =====================================================================
 */
#pragma once
#include <Arduino.h>

// =====================================================================
// 1. GÁN CHÂN  (Mục 3.3.1 báo cáo — KHÔNG dùng GPIO0/2/12/15 và GPIO34-39 cho ngõ ra)
// =====================================================================
constexpr uint8_t PIN_I2C_SDA     = 21;  // INA219 (I2C, địa chỉ 0x40)
constexpr uint8_t PIN_I2C_SCL     = 22;
constexpr uint8_t PIN_HX_DOUT     = 16;  // HX710B (MPS20N0040D) - chân OUT
constexpr uint8_t PIN_HX_SCK      = 17;  // HX710B - chân SCK
constexpr uint8_t PIN_FLOW_PCNT   = 18;  // YF-S201 qua cầu phân áp 1k/2k -> bộ đếm xung PCNT
constexpr uint8_t PIN_ESTOP       = 32;  // Nút dừng khẩn cấp E-STOP (INPUT_PULLUP, ngắt FALLING)
constexpr uint8_t PIN_BUTTON      = 33;  // Nút chức năng (INPUT_PULLUP): nhấn nhả = RESET, giữ >=5s = Captive Portal
constexpr uint8_t PIN_MOSFET      = 25;  // Module MOSFET cách ly quang (TRIG) - đóng/ngắt bơm
constexpr uint8_t PIN_LED_GREEN   = 26;  // LED xanh (qua điện trở 330 ohm)
constexpr uint8_t PIN_LED_RED     = 27;  // LED đỏ   (qua điện trở 330 ohm)
constexpr uint8_t PIN_BUZZER      = 14;  // Active Buzzer (module 3 chân có transistor)

// >>> NOTE: mức logic kích ngõ ra. Nếu module của bạn kích mức THẤP thì đổi 1 <-> 0.
//     (Dùng số 0/1 chứ không dùng HIGH/LOW vì ISR E-STOP ghi trực tiếp thanh ghi GPIO)
#define MOSFET_ON_LEVEL    1     // 1: GPIO25 = HIGH -> bơm chạy
#define MOSFET_OFF_LEVEL   (!MOSFET_ON_LEVEL)
#define LED_ON_LEVEL       1     // LED nối GPIO -> điện trở -> LED -> GND  => HIGH là sáng
#define BUZZER_ON_LEVEL    1     // Một số module buzzer kích mức THẤP (low-level trigger) -> đổi thành 0

// =====================================================================
// 2. CẢM BIẾN & HIỆU CHUẨN  (Mục 2.1, 3.3.1)
// =====================================================================
// ---- INA219 (đo U, I high-side, nhánh +12V) ----
#define INA219_ADDR          0x40
#define I2C_FREQ_HZ          400000
// >>> NOTE: dải đo 0–3.2A (shunt 0.1 ohm trên module) -> dùng setCalibration_32V_2A() trong Sensors.cpp
#define CAL_U_GAIN           1.000f   // U_thật = U_đọc * GAIN + OFFSET   (so với đồng hồ vạn năng)
#define CAL_U_OFFSET         0.000f
#define CAL_I_GAIN           1.000f   // I_thật = (I_đọc - I_offset_tự_động) * GAIN

// ---- HX710B + MPS20N0040D (áp suất, ADC 24-bit, giao tiếp 2 dây) ----
// >>> NOTE: số xung SCK thêm sau 24 xung dữ liệu. 1 => tổng 25 xung => kênh vi sai, 10 Hz (mặc định).
//     Muốn kênh/tốc độ khác thì tra datasheet HX710B rồi đổi số xung ở đây.
#define HX_EXTRA_PULSES      1
#define HX_WAIT_READY_MS     12       // chờ tối đa bao lâu để HX710B báo dữ liệu sẵn sàng (DOUT=LOW)
#define HX_STALE_LIMIT       10       // quá số chu kỳ liên tiếp không có dữ liệu mới => coi là LỖI cảm biến
// >>> NOTE QUAN TRỌNG: hệ số quy đổi ĐẾM -> kPa. Đây là GIÁ TRỊ MẶC ĐỊNH CHƯA HIỆU CHUẨN!
//     Hiệu chuẩn 2 điểm: (1) đọc raw lúc bơm tắt (offset, code tự trừ lúc khởi động),
//     (2) đọc raw tại 1 áp suất biết trước (cột nước 10 cm ≈ 0.98 kPa; hoặc đồng hồ áp), rồi
//     PRESS_KPA_PER_COUNT = áp_suất_biết_trước / (raw2 - raw_offset).   (bật DEBUG_SERIAL để xem raw)
#define PRESS_KPA_PER_COUNT  0.00004f
#define ZERO_SAMPLES         10       // số mẫu trung bình khi tự hiệu chuẩn điểm 0 (offset) lúc khởi động

// ---- YF-S201 (lưu lượng, xung Hall) qua PCNT ----
// >>> NOTE: YF-S201: f[Hz] = 7.5 * Q[L/phút]  => Q = f / 7.5. Chỉnh theo thực nghiệm (đổ nước đo bằng ca).
#define FLOW_K_HZ_PER_LPM    7.5f
#define FLOW_CAL_GAIN        1.000f
#define FLOW_PCNT_GLITCH_NS  10000    // lọc xung nhiễu phần cứng: bỏ xung ngắn hơn 10 us (tối đa ~12.7 us)

// =====================================================================
// 3. LỌC NHIỄU SỐ  (Mục 2.1.4): trung vị (khử gai) nối tiếp EMA (làm mượt)
// =====================================================================
#define SAMPLE_PERIOD_MS     100      // Ts = 100 ms, định thời tuyệt đối vTaskDelayUntil
#define MEDIAN_WINDOW        5        // cửa sổ trung vị 3–5 mẫu (số lẻ)
// >>> NOTE: alpha nhỏ = mượt nhưng chậm; alpha lớn = nhanh nhưng nhiễu hơn (0 < alpha <= 1)
#define EMA_ALPHA_ELEC       0.30f    // U, I
#define EMA_ALPHA_FLOW       0.30f    // Q
#define EMA_ALPHA_PRESS      0.30f    // p

// =====================================================================
// 4. NGƯỠNG DECISION TREE MẶC ĐỊNH  (Mục 3.3.2-3)
// =====================================================================
// !!! CẢNH BÁO: các số dưới đây chỉ là VÍ DỤ theo đặc tính bơm ly tâm trong báo cáo
//     (bình thường ~ Q 7 L/p, p 18 kPa, I 1.5 A). PHẢI thay bằng cây huấn luyện từ dữ liệu thật:
//       1) đặt DATA_LOG_MODE = 1, thu CSV   2) chạy tools/train_decision_tree.py
//       3) đặt DT_USE_TRAINED_MODEL = 1
#define DT_USE_TRAINED_MODEL 0        // 0: dùng cây mặc định trong DecisionTree.cpp; 1: dùng DecisionTree_model.h (do Python sinh ra)
#define TH_FLOW_1            1.0f     // L/phút : lưu lượng gần như bằng 0
#define TH_FLOW_2            4.5f     // L/phút : lưu lượng suy giảm
#define TH_PRESS_1           8.0f     // kPa    : áp suất thấp
#define TH_PRESS_2           24.0f    // kPa    : áp suất cao (tắc nghẽn)
#define TH_CURR_1            1.0f     // A      : dòng thấp (chạy khô)

// =====================================================================
// 5. BẢO VỆ / MÁY TRẠNG THÁI  (Mục 3.1.2b, Bảng 3.5)
// =====================================================================
#define FAULT_CONFIRM_SAMPLES   4     // xác nhận lỗi sau N mẫu liên tiếp (3–5) => phản ứng ≈ N*Ts = 400 ms
#define STARTUP_GRACE_MS        3000  // T_start: STARTING -> RUNNING (bỏ qua ML lúc bơm mồi/dòng khởi động)
#define ESTOP_RELEASE_CYCLES    3     // nút E-STOP phải nhả ổn định N chu kỳ mới cho phép RESET/ON
#define BTN_SHORT_MAX_MS        2000  // nhấn nhả < 2 s  = lệnh ngắn (RESET lỗi)
#define BTN_LONG_MS             5000  // giữ >= 5 s     = mở Captive Portal đổi Wi-Fi
// >>> NOTE: 1 = nhấn ngắn khi IDLE sẽ BẬT bơm, khi đang chạy sẽ TẮT bơm (Bảng 3.5: "lệnh ON từ Web/Nút nhấn").
//     0 = nút chỉ dùng để RESET lỗi (bật/tắt chỉ qua MQTT).
#define BTN_SHORT_TOGGLES_PUMP  1

// Mở rộng ngoài Bảng 3.5: nếu mất cảm biến (INA219 không phản hồi / HX710B không có dữ liệu) khi bơm
// đang chạy thì NGẮT bơm (trạng thái FAULT_SENSOR). Đặt 0 nếu muốn FSM đúng 6 trạng thái như báo cáo.
#define ENABLE_SENSOR_FAULT     1
#define SENSOR_FAIL_CONFIRM     5     // số chu kỳ lỗi liên tiếp

// >>> NOTE: CHẾ ĐỘ THU THẬP DỮ LIỆU ĐỂ HUẤN LUYỆN (Bước 1 mục 3.3.2-3)
//     1 = in CSV "u,i,p,q,pr,label" ra Serial (115200) mỗi chu kỳ khi bơm RUNNING, và TẮT bảo vệ của ML
//         (E-STOP + lỗi cảm biến vẫn hoạt động). Gõ '0' / '1' / '2' vào Serial Monitor để đổi nhãn:
//         0 = Bình thường, 1 = Thiếu nước đầu vào, 2 = Tắc nghẽn đầu ra.
#define DATA_LOG_MODE           0

// =====================================================================
// 6. FREERTOS  (Bảng 3.4)
// =====================================================================
#define TASK_CORE_PROTECT       1     // Task_Sensor_Protection  -> Core 1
#define TASK_CORE_NETWORK       0     // Task_Network_MQTTS      -> Core 0
#define TASK_PRIO_PROTECT       3     // cao nhất trong 2 tác vụ của ta
#define TASK_PRIO_NETWORK       1
#define TASK_PRIO_MQTT_LIB      2     // task nội bộ của esp-mqtt: phải THẤP HƠN TASK_PRIO_PROTECT
#define TASK_STACK_PROTECT      8192
#define TASK_STACK_NETWORK      12288
#define QUEUE_TELEMETRY_LEN     16    // Queue_Telemetry: Core 1 -> Core 0
#define QUEUE_COMMAND_LEN       8     // Queue_Command:   Core 0 -> Core 1
// Chu kỳ gửi telemetry (Core 1 đẩy vào Queue). 0 = tạm dừng gửi khi bơm nghỉ.
#define TELEMETRY_PERIOD_RUN_MS   1000    // 1–2 s khi bơm chạy
#define TELEMETRY_PERIOD_IDLE_MS  10000   // giãn chu kỳ khi nghỉ (heartbeat)

// =====================================================================
// 7. WI-FI & CAPTIVE PORTAL KHÔNG CHẶN  (Mục 2.3.3, 3.3.2-4)
// =====================================================================
#define PORTAL_AP_NAME           "Lucifer"   // tên Wi-Fi của thiết bị khi vào chế độ cấu hình
#define PORTAL_AP_PASS           "12345678"       // >= 8 ký tự; để "" nếu muốn mạng mở
#define PORTAL_TIMEOUT_S         180              // tự đóng portal sau 180 s nếu không ai cấu hình
#define PORTAL_COOLDOWN_MS       300000UL         // sau khi portal đóng, 5 phút sau mới tự mở lại
#define WIFI_CONNECT_TIMEOUT_MS  15000UL          // 1 lần thử kết nối tối đa 15 s
#define WIFI_PORTAL_AFTER_MS     120000UL         // mất Wi-Fi liên tục > 120 s (hoặc chưa có cấu hình) => mở Portal
// Giãn cách thử kết nối lại (ms): 5s, 10s, 20s, 30s, rồi giữ 30s
static const uint32_t WIFI_RETRY_BACKOFF_MS[] = {5000, 10000, 20000, 30000};
#define NTP_TZ_OFFSET_S          (7 * 3600)       // UTC+7 (Việt Nam)
#define NTP_SERVER_1             "pool.ntp.org"
#define NTP_SERVER_2             "time.google.com"
#define NVS_NAMESPACE_WIFI       "wifi"           // vùng Flash NVS lưu SSID/Password

// =====================================================================
// 8. MQTTS  (Bảng 3.6)
// =====================================================================
// >>> NOTE: ĐIỀN THÔNG TIN BROKER CỦA BẠN (ví dụ HiveMQ Cloud / EMQX Cloud, cổng TLS 8883)
#define MQTT_URI              "mqtts://YOUR-CLUSTER.s1.eu.hivemq.cloud:8883"
#define MQTT_USER             "your_username"
#define MQTT_PASS             "your_password"
#define MQTT_CLIENT_ID_PREFIX "pump-esp32-"       // + 6 số cuối MAC
#define MQTT_KEEPALIVE_S      30                  // Keep-Alive, cũng là thời gian Broker phát LWT khi mất kết nối
#define MQTT_RECONNECT_MS     5000

// ---- Xác thực TLS ----
// >>> NOTE: chọn MQTT_TLS_VERIFY_MODE:
//   0 = Mã hóa TLS nhưng KHÔNG kiểm tra chứng chỉ server (chạy ngay, chỉ nên dùng khi thử nghiệm)
//   1 = Xác thực server bằng CA gốc dán ở MQTT_ROOT_CA_PEM bên dưới (KHUYÊN DÙNG khi nộp/triển khai)
//       Với HiveMQ Cloud: CA gốc là "ISRG Root X1" (tải tại letsencrypt.org/certs/isrgrootx1.pem)
//   2 = Dùng bộ CA gốc đi kèm firmware (chỉ khi bản Arduino-ESP32 của bạn có esp_crt_bundle.h)
#define MQTT_TLS_VERIFY_MODE  0
static const char MQTT_ROOT_CA_PEM[] = R"EOF(
-----BEGIN CERTIFICATE-----
DAN-NOI-DUNG-PEM-CUA-CA-GOC-VAO-DAY
-----END CERTIFICATE-----
)EOF";

// ---- Topic ----
#define TOPIC_TELEMETRY       "pump/telemetry"    // ESP32 -> Web | QoS0 | Retain=false
#define TOPIC_ALERT           "pump/alert"        // ESP32 -> Web | QoS1 | Retain=true
#define TOPIC_STATUS          "pump/status"       // ESP32 -> Broker | QoS1 | Retain=true | LWT = "offline"
#define TOPIC_CMD             "pump/cmd"          // Web -> ESP32 | QoS1 | Retain=false
#define QOS_TELEMETRY         0
#define QOS_ALERT             1
#define QOS_STATUS            1
#define QOS_CMD               1

// =====================================================================
// 8b. FIREBASE REALTIME DATABASE  (ESP32 <-> Firebase qua HTTPS/REST, cây pump_system/device_01)
// =====================================================================
#define FIREBASE_ENABLE          1       // 0 = tắt hoàn toàn
// >>> NOTE: chép ĐÚNG URL ở Firebase Console -> Realtime Database (có thể là ...firebaseio.com hoặc
//     ...<vùng>.firebasedatabase.app), KHÔNG có dấu "/" ở cuối.
#define FIREBASE_DB_URL          "https://smart-water-pump-c6cdc-default-rtdb.firebaseio.com"
#define FIREBASE_DEVICE_PATH     "/pump_system/device_01"     // đổi device_01 nếu có nhiều thiết bị
// >>> NOTE: khóa xác thực gắn vào ?auth=... . Để "" nếu Rules cho phép đọc/ghi (chỉ nên dùng khi thử nghiệm).
//     KHÔNG đưa khóa này lên GitHub/báo cáo công khai.
#define FIREBASE_AUTH            ""
#define FIREBASE_PERIOD_RUN_MS   5000    // cập nhật telemetry/status/ai_result mỗi 5 s khi bơm hoạt động
#define FIREBASE_PERIOD_IDLE_MS  10000   // mỗi 10 s khi nghỉ (đồng thời là nhịp "last_seen" — Web nên coi OFFLINE nếu > ~30 s)
#define FIREBASE_POLL_CONTROL_MS 2000    // chu kỳ hỏi lệnh điều khiển (control). Nhỏ = phản hồi nhanh nhưng tốn băng thông
#define FIREBASE_ACK_TIMEOUT_MS  2500    // chờ FSM thực thi lệnh; quá hạn -> ack REJECTED
#define FIREBASE_RETRY_MS        10000   // lỗi mạng/HTTP: thử lại sau 10 s
#define FIREBASE_QUEUE_FAULT_LEN 8       // bộ đệm RAM cảnh báo chờ ghi fault_logs (mất khi reset)
// Hệ thống hiện KHÔNG có MPU6050; để giữ đủ cấu trúc cây, ghi vibration_rms = FIREBASE_VIBRATION_VALUE.
// Đặt FIREBASE_WRITE_VIBRATION 0 để không ghi trường này.
#define FIREBASE_WRITE_VIBRATION 1
#define FIREBASE_VIBRATION_VALUE 0.0f
#define FIREBASE_TLS_VERIFY      0       // 0: chỉ mã hóa; 1: xác thực bằng FIREBASE_ROOT_CA_PEM bên dưới
static const char FIREBASE_ROOT_CA_PEM[] = R"EOF(
-----BEGIN CERTIFICATE-----
DAN-NOI-DUNG-PEM-CUA-CA-GOC-VAO-DAY
-----END CERTIFICATE-----
)EOF";
#define TASK_PRIO_FIREBASE       1
#define TASK_STACK_FIREBASE      12288

// =====================================================================
// 9. TIẾT KIỆM NĂNG LƯỢNG  (Mục 2.3.1)
// =====================================================================
// >>> NOTE: khi FSM = IDLE: hạ xung nhịp + Modem-Sleep (thức theo chu kỳ DTIM của router).
//     Khi bơm chạy / có lệnh: trả về xung nhịp tối đa + tắt ngủ Wi-Fi.
//     (esp_pm_configure() cần bật CONFIG_PM_ENABLE trong sdkconfig – thường không có trong Arduino,
//      nên dùng setCpuFrequencyMhz() + WiFi.setSleep(); Wi-Fi yêu cầu CPU >= 80 MHz.)
#define CPU_FREQ_ACTIVE_MHZ   240
#define CPU_FREQ_IDLE_MHZ     80
#define WIFI_PS_MODE_IDLE     WIFI_PS_MIN_MODEM   // WIFI_PS_MAX_MODEM tiết kiệm hơn nhưng trễ đánh thức lớn hơn
#define WIFI_PS_MODE_ACTIVE   WIFI_PS_NONE

// =====================================================================
// 10. DEBUG
// =====================================================================
#define SERIAL_BAUD           115200
#define DEBUG_SERIAL          1       // 1: in dòng trạng thái mỗi giây (U, I, P, Q, p, raw HX710B, FSM, ML...)
#define DEBUG_PERIOD_MS       1000
