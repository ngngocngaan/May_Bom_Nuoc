/*
 * =====================================================================
 *  MayBomThongMinh.ino  —  FILE CHÍNH (main)
 *  Hệ thống giám sát, phát hiện sự cố và bảo vệ máy bơm nước thông minh
 *  ESP32 DevKit V1 • FreeRTOS 2 nhân • Decision Tree tại biên • MQTTS
 * =====================================================================
 *  CẤU TRÚC FILE (mỗi chức năng 1 file):
 *   Config.h            Toàn bộ thông số: chân, hiệu chuẩn, ngưỡng, Wi-Fi, MQTT, năng lượng
 *   SharedTypes.h       Kiểu dữ liệu dùng chung (enum, struct, Queue)
 *   Filters.h           Lọc trung vị + EMA
 *   Sensors.h/.cpp      INA219 (I2C) • HX710B+MPS20N0040D (2 dây) • YF-S201 (PCNT)
 *   DecisionTree.h/.cpp Suy luận Decision Tree (if-else) / DecisionTree_model.h do Python sinh ra
 *   SystemLogic.h/.cpp  Mealy FSM + Task_Sensor_Protection (Core 1)
 *   OutputControl.h/.cpp  MOSFET (GPIO25) • Còi (GPIO14) • LED xanh/đỏ (GPIO26/27)
 *   InputControl.h/.cpp   E-STOP (GPIO32, ISR) • Nút chức năng (GPIO33)
 *   NetworkTask.h/.cpp  Task_Network_MQTTS (Core 0): Wi-Fi + NVS + Captive Portal + năng lượng
 *   MqttManager.h/.cpp  MQTTS: QoS0/QoS1, LWT, Retain, CLEARED
 *   FirebaseManager.h/.cpp  Đồng bộ telemetry/status/ai_result/fault_logs + nhận lệnh control qua Firebase (HTTPS REST)
 *
 *  KIẾN TRÚC (Bảng 3.4):
 *   Core 1 | Task_Sensor_Protection (ưu tiên 3): đọc cảm biến -> lọc -> Decision Tree -> FSM -> ngõ ra
 *          | ISR_ESTOP: cắt MOSFET ngay trong ngắt
 *   Core 0 | Task_Network_MQTTS (ưu tiên 1): Wi-Fi, Captive Portal, MQTTS, Modem-Sleep
 *   Liên nhân: Queue_Telemetry (Core1 -> Core0) • Queue_Command (Core0 -> Core1) • Task Notification
 *
 *  THƯ VIỆN CẦN CÀI (Library Manager):
 *   - Adafruit INA219  (kèm Adafruit BusIO) — thư viện DUY NHẤT cần cài thêm
 *   (Captive Portal dùng WebServer + DNSServer có sẵn trong core ESP32 — KHÔNG cần cài WiFiManager)
 *  Board: "ESP32 Dev Module" (Arduino-ESP32 2.0.x hoặc 3.x)
 * =====================================================================
 */
#include "Config.h"
#include "SharedTypes.h"
#include "OutputControl.h"
#include "SystemLogic.h"
#include "NetworkTask.h"
#include "FirebaseManager.h"

QueueHandle_t g_queueTelemetry = nullptr;   // Core 1 -> Core 0 : telemetry + sự kiện/cảnh báo
QueueHandle_t g_queueCommand   = nullptr;   // Core 0 -> Core 1 : lệnh ON/OFF/RESET

static TaskHandle_t s_hProtect = nullptr;
static TaskHandle_t s_hNetwork = nullptr;

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(200);
  Serial.println();
  Serial.println("=== HE THONG GIAM SAT & BAO VE MAY BOM THONG MINH (ESP32) ===");

  // >>> NOTE: BƯỚC 1 — đưa ngõ ra về trạng thái AN TOÀN (bơm tắt) trước mọi thứ khác
  Output::begin();

  // >>> NOTE: BƯỚC 2 — tạo Queue liên nhân
  g_queueTelemetry = xQueueCreate(QUEUE_TELEMETRY_LEN, sizeof(TelemetryMsg));
  g_queueCommand   = xQueueCreate(QUEUE_COMMAND_LEN,   sizeof(Cmd_t));
  if (!g_queueTelemetry || !g_queueCommand) {
    Serial.println("[MAIN] LOI: khong tao duoc Queue (het RAM?)");
    while (true) delay(1000);                           // bơm vẫn đang TẮT
  }

  // >>> NOTE: BƯỚC 3 — tạo 2 tác vụ, ghim cứng vào 2 nhân (xTaskCreatePinnedToCore)
  //   Core 1: bảo vệ thời gian thực (ưu tiên cao)   Core 0: mạng (ưu tiên thấp)
  xTaskCreatePinnedToCore(Logic::protectionTask, "Task_Sensor_Protection",
                          TASK_STACK_PROTECT, nullptr, TASK_PRIO_PROTECT, &s_hProtect, TASK_CORE_PROTECT);
  xTaskCreatePinnedToCore(NetLink::networkTask, "Task_Network_MQTTS",
                          TASK_STACK_NETWORK, nullptr, TASK_PRIO_NETWORK, &s_hNetwork, TASK_CORE_NETWORK);
  FirebaseLink::begin();   // Task_Firebase (Core 0, ưu tiên thấp): đồng bộ cây pump_system/device_01 với Firebase
}

void loop() {
  vTaskDelete(NULL);   // loop() không còn việc gì: toàn bộ công việc nằm trong 2 tác vụ FreeRTOS
}
