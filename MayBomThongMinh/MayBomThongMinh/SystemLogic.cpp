/*
 * SystemLogic.cpp — Mealy FSM + vòng lặp bảo vệ thời gian thực trên Core 1
 *
 * Vòng lặp mỗi Ts = 100 ms (định thời TUYỆT ĐỐI vTaskDelayUntil, không trôi chu kỳ):
 *   1. Quét nút nhấn / E-STOP
 *   2. Đọc & lọc cảm biến  -> vector X = [U, I, P, Q, p]
 *   3. Decision Tree       -> nhãn ML (0/1/2)
 *   4. Mealy FSM           -> quyết định MOSFET / Còi / LED (ngõ ra gắn với CHUYỂN TRẠNG THÁI)
 *   5. Đẩy dữ liệu sang Core 0 qua Queue_Telemetry (không chờ, không chặn)
 * Toàn bộ vòng lặp KHÔNG gọi hàm mạng nào => mất Wi-Fi/Internet không ảnh hưởng bảo vệ.
 *
 * BẢNG CHUYỂN TRẠNG THÁI (Bảng 3.5)
 *  IDLE        --ON-->                 STARTING    : mở GPIO25, reset bộ đếm lỗi, khởi động timer T_start
 *  STARTING    --hết T_start-->        RUNNING     : LED xanh sáng; cho phép Decision Tree bảo vệ
 *  RUNNING     --OFF-->                IDLE        : ngắt GPIO25 (Core 0 sẽ bật Modem-Sleep/hạ xung)
 *  RUNNING     --DRY x N mẫu-->        FAULT_DRY   : ngắt GPIO25, còi + LED đỏ, gửi DRY_RUN (QoS1, Retain)
 *  RUNNING     --BLOCK x N mẫu-->      FAULT_BLOCK : ngắt GPIO25, còi + LED đỏ, gửi BLOCKAGE (QoS1, Retain)
 *  RUNNING/STARTING --E-STOP-->        ESTOP_LOCK  : ngắt trong ISR, còi + LED đỏ, gửi ESTOP (QoS1)
 *  FAULT_xxx, ESTOP_LOCK --RESET & nhả E-STOP--> IDLE : tắt còi + LED đỏ, gửi CLEARED (QoS1, Retain)
 *  Bổ sung (ngoài bảng): STARTING --OFF--> IDLE ; RUNNING/STARTING --mất cảm biến--> FAULT_SENSOR
 */
#include "SystemLogic.h"
#include "Config.h"
#include "Sensors.h"
#include "DecisionTree.h"
#include "OutputControl.h"
#include "InputControl.h"
#include "NetworkTask.h"
#include "freertos/timers.h"
#include "esp_task_wdt.h"

namespace Logic {

// ===== trạng thái FSM =====
static volatile FsmState_t  s_state = FSM_IDLE;
static volatile AlertCode_t s_alert = ALERT_CLEARED;
static uint8_t  s_cntDry = 0, s_cntBlock = 0, s_cntSensor = 0;
static uint32_t s_startMs = 0;
static TimerHandle_t s_startTimer = nullptr;
static TaskHandle_t  s_self = nullptr;
static SensorData    s_last = {};
static PumpClass_t   s_ml = STATE_NORMAL;
static uint8_t       s_label = 0;            // nhãn khi DATA_LOG_MODE
static bool          s_zeroReq = false;      // yêu cầu hiệu chuẩn lại điểm 0 (gõ 'z' ở Serial)
static uint32_t      s_maxInferUs = 0;

typedef enum { EV_CMD_ON, EV_CMD_OFF, EV_CMD_RESET, EV_ESTOP, EV_START_DONE,
               EV_ML_DRY, EV_ML_BLOCK, EV_SENSOR_FAIL } Event_t;

FsmState_t  state()        { return s_state; }
AlertCode_t currentAlert() { return s_alert; }

const char *stateName(FsmState_t s) {
  switch (s) {
    case FSM_IDLE:         return "IDLE";
    case FSM_STARTING:     return "STARTING";
    case FSM_RUNNING:      return "RUNNING";
    case FSM_FAULT_DRY:    return "FAULT_DRY";
    case FSM_FAULT_BLOCK:  return "FAULT_BLOCK";
    case FSM_ESTOP_LOCK:   return "ESTOP_LOCK";
    case FSM_FAULT_SENSOR: return "FAULT_SENSOR";
  }
  return "?";
}

// ---------------------------------------------------------------------
// Gửi gói tin sang Core 0 (Queue_Telemetry) — KHÔNG BAO GIỜ chặn Core 1
// ---------------------------------------------------------------------
static void sendToNet(const TelemetryMsg &m, bool important) {
  if (!g_queueTelemetry) return;
  if (xQueueSend(g_queueTelemetry, &m, 0) != pdTRUE && important) {
    TelemetryMsg drop;                                  // hàng đợi đầy: bỏ gói cũ nhất để nhường chỗ cho sự kiện
    xQueueReceive(g_queueTelemetry, &drop, 0);
    xQueueSend(g_queueTelemetry, &m, 0);
  }
}

static void postEvent(AlertCode_t alert) {
  TelemetryMsg m = {};
  m.type = MSG_EVENT; m.d = s_last; m.fsm = s_state; m.ml = s_ml; m.alert = alert;
  sendToNet(m, true);
}

// Software Timer: hết thời gian STARTING -> chỉ gửi Task Notification (không đụng vào FSM trong ngữ cảnh timer)
static void startTimerCb(TimerHandle_t) {
  if (s_self) xTaskNotify(s_self, NOTIFY_START_DONE, eSetBits);
}

// ---------------------------------------------------------------------
// Các hành động ngõ ra (Mealy: gắn với chuyển trạng thái)
// ---------------------------------------------------------------------
static bool canStart() {
  if (InputControl::estopPressed())  return false;      // FSM luôn kiểm tra điều kiện an toàn trước khi đóng tải
  if (!InputControl::estopReleasedStable()) return false;
#if ENABLE_SENSOR_FAULT
  if (!s_last.valid) return false;                      // không khởi động khi mù cảm biến
#endif
  return true;
}

static void reject(const char *why) {
  Serial.printf("[FSM] Tu choi lenh: %s\n", why);
  Output::beep(2);
}

static void startPump() {
  if (!canStart()) { reject("E-STOP dang nhan hoac cam bien loi"); return; }
  s_cntDry = s_cntBlock = s_cntSensor = 0;              // reset bộ đếm xác nhận lỗi
  if (!Output::pumpOn()) { reject("E-STOP"); return; }  // >>> mở GPIO25 (chạy bơm)
  Output::showState(FSM_STARTING);
  s_startMs = millis();
  xTimerChangePeriod(s_startTimer, pdMS_TO_TICKS(STARTUP_GRACE_MS), 0);   // >>> T_start
  xTimerStart(s_startTimer, 0);
  s_state = FSM_STARTING;
  postEvent(ALERT_NONE);                                // Core 0 sẽ khôi phục xung nhịp + tắt Modem-Sleep
}

static void stopPump() {
  xTimerStop(s_startTimer, 0);
  Output::pumpOff();                                    // >>> ngắt GPIO25
  Output::showState(FSM_IDLE);
  s_state = FSM_IDLE;
  postEvent(ALERT_NONE);                                // Core 0 sẽ bật Modem-Sleep + hạ xung nhịp
}

static void trip(FsmState_t fault, AlertCode_t alert) {
  xTimerStop(s_startTimer, 0);
  Output::pumpOff();                                    // >>> ngắt bơm trước tiên
  Output::showState(fault);                             // bật còi + LED đỏ
  s_state = fault;
  s_alert = alert;
  Serial.printf("[FSM] SU CO -> %s\n", stateName(fault));
  postEvent(alert);                                     // QoS1 + Retain (Core 0 xuất bản)
}

static void tryReset() {
  if (!InputControl::estopReleasedStable()) { reject("RESET khi E-STOP chua nha"); return; }
  Output::showState(FSM_IDLE);                          // tắt còi + LED đỏ
  s_state = FSM_IDLE;
  s_alert = ALERT_CLEARED;
  s_cntDry = s_cntBlock = s_cntSensor = 0;
  Serial.println("[FSM] RESET -> IDLE (CLEARED)");
  postEvent(ALERT_CLEARED);                             // CLEARED (QoS1, Retain)
}

// ---------------------------------------------------------------------
// Hàm chuyển trạng thái chính
// ---------------------------------------------------------------------
static void fsmEvent(Event_t ev) {
  switch (s_state) {
    case FSM_IDLE:
      if (ev == EV_CMD_ON) startPump();
      break;

    case FSM_STARTING:
      if (ev == EV_START_DONE) {
        if (millis() - s_startMs + 50 >= STARTUP_GRACE_MS) {      // chống Notification cũ còn sót
          Output::showState(FSM_RUNNING);
          s_state = FSM_RUNNING;
          postEvent(ALERT_NONE);
        }
      }
      else if (ev == EV_CMD_OFF)     stopPump();
      else if (ev == EV_ESTOP)       trip(FSM_ESTOP_LOCK, ALERT_ESTOP);
#if ENABLE_SENSOR_FAULT
      else if (ev == EV_SENSOR_FAIL) trip(FSM_FAULT_SENSOR, ALERT_SENSOR);
#endif
      break;

    case FSM_RUNNING:
      if      (ev == EV_CMD_OFF)     stopPump();
      else if (ev == EV_ML_DRY)      trip(FSM_FAULT_DRY,   ALERT_DRY_RUN);
      else if (ev == EV_ML_BLOCK)    trip(FSM_FAULT_BLOCK, ALERT_BLOCKAGE);
      else if (ev == EV_ESTOP)       trip(FSM_ESTOP_LOCK,  ALERT_ESTOP);
#if ENABLE_SENSOR_FAULT
      else if (ev == EV_SENSOR_FAIL) trip(FSM_FAULT_SENSOR, ALERT_SENSOR);
#endif
      break;

    case FSM_FAULT_DRY:
    case FSM_FAULT_BLOCK:
    case FSM_ESTOP_LOCK:
    case FSM_FAULT_SENSOR:
      if (ev == EV_CMD_RESET) tryReset();
      else if (ev == EV_CMD_ON) reject("dang bi khoa loi, can RESET");   // ngăn tự khởi động khi chưa khắc phục
      break;
  }
}

// ---------------------------------------------------------------------
// 1 chu kỳ xử lý logic
// ---------------------------------------------------------------------
static void step(const SensorData &d, PumpClass_t ml) {
  // (1) Sự kiện từ ISR / Software Timer (Task Notification) — E-STOP được xử lý TRƯỚC TIÊN
  uint32_t bits = 0;
  if (xTaskNotifyWait(0, 0xFFFFFFFFUL, &bits, 0) == pdTRUE) {
    if (bits & NOTIFY_ESTOP)      fsmEvent(EV_ESTOP);
    if (bits & NOTIFY_START_DONE) fsmEvent(EV_START_DONE);
  }

  // (2) Lệnh từ xa (Queue_Command: Core 0 -> Core 1)
  Cmd_t cmd;
  while (g_queueCommand && xQueueReceive(g_queueCommand, &cmd, 0) == pdTRUE) {
    if      (cmd == CMD_ON)    fsmEvent(EV_CMD_ON);
    else if (cmd == CMD_OFF)   fsmEvent(EV_CMD_OFF);
    else if (cmd == CMD_RESET) fsmEvent(EV_CMD_RESET);
  }

  // (3) Nút chức năng tại chỗ
  ButtonEvent_t be = InputControl::pollButton();
  if (be == BTN_LONG) {
    Serial.println("[BTN] Giu >= 5 s -> mo Captive Portal doi Wi-Fi");
    Output::beep(3);
    NetLink::requestPortal();                           // Core 0 xử lý, Core 1 không bị chặn
  } else if (be == BTN_SHORT) {
    switch (s_state) {                                  // nhấn nhả < 2 s
      case FSM_FAULT_DRY: case FSM_FAULT_BLOCK: case FSM_ESTOP_LOCK: case FSM_FAULT_SENSOR:
        fsmEvent(EV_CMD_RESET); break;                  // giải tỏa khóa lỗi
#if BTN_SHORT_TOGGLES_PUMP
      case FSM_IDLE:                      fsmEvent(EV_CMD_ON);  break;
      case FSM_STARTING: case FSM_RUNNING: fsmEvent(EV_CMD_OFF); break;
#else
      default: break;
#endif
    }
  }

  // (4) Bảo vệ bằng Decision Tree: xác nhận lỗi sau N mẫu LIÊN TIẾP (chống nhiễu tức thời)
#if !DATA_LOG_MODE
  if (s_state == FSM_RUNNING) {
    if      (ml == STATE_DRY_RUN)  { s_cntDry++;  s_cntBlock = 0; }
    else if (ml == STATE_BLOCKAGE) { s_cntBlock++; s_cntDry = 0; }
    else                           { s_cntDry = s_cntBlock = 0; }
    if      (s_cntDry   >= FAULT_CONFIRM_SAMPLES) fsmEvent(EV_ML_DRY);
    else if (s_cntBlock >= FAULT_CONFIRM_SAMPLES) fsmEvent(EV_ML_BLOCK);
  }
#endif

  // (5) Mất cảm biến khi bơm đang chạy
#if ENABLE_SENSOR_FAULT
  if (s_state == FSM_STARTING || s_state == FSM_RUNNING) {
    if (!d.valid) { if (++s_cntSensor >= SENSOR_FAIL_CONFIRM) fsmEvent(EV_SENSOR_FAIL); }
    else          { s_cntSensor = 0; }
  }
#endif
  (void)d; (void)ml;
}

// ---------------------------------------------------------------------
// Lệnh gõ từ Serial Monitor (debug / thu thập dữ liệu)
// ---------------------------------------------------------------------
static void handleSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '0' || c == '1' || c == '2') {
      s_label = c - '0';
      Serial.printf("[LOG] Nhan = %u (0=Binh thuong, 1=Thieu nuoc, 2=Tac nghen)\n", s_label);
    } else if (c == 'z' || c == 'Z') {
      if (s_state == FSM_IDLE) s_zeroReq = true;
      else Serial.println("[SENS] Chi hieu chuan khi bom DANG TAT (IDLE)");
    }
  }
}

// =====================================================================
// Task_Sensor_Protection  (Core 1, ưu tiên cao)
// =====================================================================
void protectionTask(void *) {
  s_self = xTaskGetCurrentTaskHandle();
  s_startTimer = xTimerCreate("tStart", pdMS_TO_TICKS(STARTUP_GRACE_MS), pdFALSE, nullptr, startTimerCb);

  // Khởi tạo phần cứng trên Core 1 (I2C, PCNT, ISR đều thuộc Core 1)
  Sensors::begin();
  Sensors::calibrateZero();
  InputControl::begin(s_self);                          // attachInterrupt() chạy trên Core 1

  esp_task_wdt_add(NULL);                               // Watchdog: nếu vòng lặp treo thì MCU reset => MOSFET về mức tắt
  Serial.println("[CORE1] Task_Sensor_Protection san sang");
#if DATA_LOG_MODE
  Serial.println("[LOG] DATA_LOG_MODE=1: CSV u,i,p,q,pr,label (go 0/1/2 de doi nhan). Bao ve ML dang TAT!");
  Serial.println("u,i,p,q,pr,label");
#endif

  const TickType_t period = pdMS_TO_TICKS(SAMPLE_PERIOD_MS);
  TickType_t lastWake = xTaskGetTickCount();
  uint32_t telCnt = 0, dbgMs = 0;

  for (;;) {
    vTaskDelayUntil(&lastWake, period);                 // >>> NOTE: định thời TUYỆT ĐỐI, không trôi chu kỳ
    esp_task_wdt_reset();
    uint32_t nowMs = millis();

    InputControl::update(nowMs);

    // ---- đọc + lọc cảm biến ----
    SensorData d;
    Sensors::sample(d);
    s_last = d;

    // ---- suy luận Decision Tree (đo thời gian để kiểm tra yêu cầu < 1 ms) ----
    uint32_t t0 = micros();
    s_ml = d.valid ? dt_predict(d.u, d.i, d.p, d.q, d.pr) : STATE_NORMAL;
    uint32_t dtUs = micros() - t0;
    if (dtUs > s_maxInferUs) s_maxInferUs = dtUs;

    // ---- Mealy FSM ----
    step(d, s_ml);
    Output::update();

    // ---- thu thập dữ liệu / debug ----
#if DATA_LOG_MODE
    if (s_state == FSM_RUNNING)
      Serial.printf("%.3f,%.3f,%.3f,%.3f,%.3f,%u\n", d.u, d.i, d.p, d.q, d.pr, s_label);
    handleSerial();
#else
    handleSerial();
  #if DEBUG_SERIAL
    if (nowMs - dbgMs >= DEBUG_PERIOD_MS) {
      dbgMs = nowMs;
      char raw[96]; Sensors::debugLine(raw, sizeof raw);
      Serial.printf("[%s] ML=%u U=%.2fV I=%.2fA P=%.1fW Q=%.2fL/p p=%.2fkPa | %s | DT<=%luus\n",
                    stateName(s_state), (unsigned)s_ml, d.u, d.i, d.p, d.q, d.pr, raw, (unsigned long)s_maxInferUs);
    }
  #endif
#endif
    (void)dbgMs;

    // ---- hiệu chuẩn lại điểm 0 theo yêu cầu (chỉ khi IDLE) ----
    if (s_zeroReq) {
      s_zeroReq = false;
      Serial.println("[SENS] Hieu chuan lai diem 0...");
      Sensors::calibrateZero();
      lastWake = xTaskGetTickCount();                   // bỏ qua các chu kỳ đã lỡ, tránh chạy dồn
    }

    // ---- đẩy telemetry định kỳ sang Core 0 ----
    uint32_t periodMs = (s_state == FSM_IDLE) ? TELEMETRY_PERIOD_IDLE_MS : TELEMETRY_PERIOD_RUN_MS;
    if (periodMs > 0 && ++telCnt >= (periodMs / SAMPLE_PERIOD_MS)) {
      telCnt = 0;
      TelemetryMsg m = {};
      m.type = MSG_TELEMETRY; m.d = d; m.fsm = s_state; m.ml = s_ml; m.alert = ALERT_NONE;
      sendToNet(m, false);
    }
  }
}

}  // namespace Logic
