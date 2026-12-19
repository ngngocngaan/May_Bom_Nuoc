/*
 * OutputControl.h — Khối chấp hành & cảnh báo tại chỗ (Mục 3.3.1-c)
 *   GPIO25 : MOSFET đóng/ngắt bơm (low-side, qua optocoupler)
 *   GPIO26 : LED xanh      GPIO27 : LED đỏ      GPIO14 : còi Active Buzzer
 * Hoạt động hoàn toàn cục bộ, KHÔNG phụ thuộc Wi-Fi/Internet.
 */
#pragma once
#include "SharedTypes.h"

namespace Output {
  void begin();                     // đưa mọi ngõ ra về trạng thái AN TOÀN (bơm tắt) — gọi đầu tiên
  bool pumpOn();                    // đóng MOSFET. Trả về false nếu E-STOP đang nhấn (từ chối)
  void pumpOff();                   // ngắt MOSFET
  bool pumpIsOn();
  void showState(FsmState_t s);     // đặt kiểu nháy LED/còi theo trạng thái FSM (áp dụng ngay)
  void beep(uint8_t n);             // n tiếng bíp ngắn (phản hồi nút nhấn / từ chối lệnh)
  void update();                    // gọi mỗi chu kỳ 100 ms để chạy mẫu nháy
}
