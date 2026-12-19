/*
 * SystemLogic.h — Mealy FSM bảo vệ + Task_Sensor_Protection (Core 1)  (Bảng 3.4, 3.5)
 */
#pragma once
#include "SharedTypes.h"

namespace Logic {
  // Thân tác vụ Task_Sensor_Protection. Tạo bằng xTaskCreatePinnedToCore() ở file .ino (Core 1).
  void protectionTask(void *arg);

  // Đọc nhanh (volatile) cho Core 0 / debug
  FsmState_t  state();
  AlertCode_t currentAlert();    // cảnh báo đang tồn tại (ALERT_CLEARED nếu không có)
  const char *stateName(FsmState_t s);
}
