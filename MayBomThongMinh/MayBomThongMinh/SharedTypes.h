/*
 * SharedTypes.h — Kiểu dữ liệu dùng chung giữa Core 1 (bảo vệ) và Core 0 (mạng)
 */
#pragma once
#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

// ---- Nhãn phân loại của Decision Tree (đúng như Mục 3.3.2-3 báo cáo) ----
typedef enum {
  STATE_NORMAL   = 0,   // Hoạt động bình thường
  STATE_DRY_RUN  = 1,   // Thiếu nước đầu vào (chạy khô)
  STATE_BLOCKAGE = 2    // Tắc nghẽn đầu ra một phần
} PumpClass_t;

// ---- Trạng thái Mealy FSM (Bảng 3.5). Số thứ tự được gửi trong telemetry: "fsm":n ----
typedef enum : uint8_t {
  FSM_IDLE         = 0,
  FSM_STARTING     = 1,
  FSM_RUNNING      = 2,
  FSM_FAULT_DRY    = 3,
  FSM_FAULT_BLOCK  = 4,
  FSM_ESTOP_LOCK   = 5,
  FSM_FAULT_SENSOR = 6    // mở rộng ngoài Bảng 3.5 (tắt bằng ENABLE_SENSOR_FAULT = 0)
} FsmState_t;

// ---- Mã cảnh báo -> payload "code" của topic pump/alert ----
typedef enum : uint8_t {
  ALERT_NONE     = 0,   // bản tin này không mang cảnh báo
  ALERT_DRY_RUN  = 1,   // "DRY_RUN"
  ALERT_BLOCKAGE = 2,   // "BLOCKAGE"
  ALERT_ESTOP    = 3,   // "ESTOP"
  ALERT_SENSOR   = 4,   // "SENSOR_ERR"
  ALERT_CLEARED  = 5    // "CLEARED"
} AlertCode_t;

// ---- Lệnh điều khiển từ xa (Core 0 -> Core 1) ----
typedef enum : uint8_t { CMD_NONE = 0, CMD_ON, CMD_OFF, CMD_RESET } Cmd_t;

// ---- Vector đặc trưng đã hiệu chuẩn + lọc: X = [U, I, P, Q, p] ----
struct SensorData {
  float u;      // điện áp (V)
  float i;      // dòng điện (A)
  float p;      // công suất P = U*I (W)
  float q;      // lưu lượng (L/phút)
  float pr;     // áp suất (kPa)
  bool  valid;  // false nếu mất INA219 hoặc HX710B
};

// ---- Gói tin Queue_Telemetry (Core 1 -> Core 0) ----
typedef enum : uint8_t {
  MSG_TELEMETRY = 0,    // số liệu định kỳ
  MSG_EVENT     = 1     // chuyển trạng thái FSM / cảnh báo (gửi NGAY)
} MsgType_t;

struct TelemetryMsg {
  MsgType_t type;
  SensorData d;
  uint8_t fsm;          // FsmState_t
  uint8_t ml;           // PumpClass_t
  uint8_t alert;        // AlertCode_t (ALERT_NONE nếu không có)
};

// ---- Bit Task Notification gửi tới Task_Sensor_Protection ----
#define NOTIFY_ESTOP        (1UL << 0)   // từ ISR_ESTOP
#define NOTIFY_START_DONE   (1UL << 1)   // từ Software Timer: hết thời gian STARTING

// Hàng đợi liên nhân (được tạo trong file .ino)
extern QueueHandle_t g_queueTelemetry;
extern QueueHandle_t g_queueCommand;
