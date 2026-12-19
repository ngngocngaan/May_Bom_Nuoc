/*
 * InputControl.h — Khối giao tiếp vật lý tại chỗ (Mục 3.3.1-c)
 *   GPIO32 : E-STOP  — ngắt cứng FALLING, cắt MOSFET ngay trong ISR
 *   GPIO33 : Nút chức năng — nhấn nhả < 2 s = RESET ; giữ >= 5 s = Captive Portal
 */
#pragma once
#include "SharedTypes.h"

typedef enum { BTN_NONE = 0, BTN_SHORT, BTN_LONG } ButtonEvent_t;

namespace InputControl {
  // Gọi từ Task_Sensor_Protection (Core 1) để ISR được gắn vào Core 1.
  void begin(TaskHandle_t protectionTask);
  void update(uint32_t nowMs);          // mỗi chu kỳ 100 ms: quét nút, debounce E-STOP
  ButtonEvent_t pollButton();           // lấy & xóa sự kiện nút
  bool estopPressed();                  // E-STOP đang nhấn (đọc trực tiếp chân)
  bool estopReleasedStable();           // E-STOP đã nhả liên tục >= ESTOP_RELEASE_CYCLES chu kỳ
}
