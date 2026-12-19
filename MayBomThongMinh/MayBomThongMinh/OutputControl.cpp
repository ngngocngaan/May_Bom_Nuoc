/*
 * OutputControl.cpp
 *
 * Mẫu nháy dùng mặt nạ 16 bit: mỗi bit = 1 chu kỳ 100 ms, lặp lại sau 1.6 s.
 *   0xFFFF = sáng/kêu liên tục      0x5555 = nháy nhanh 5 Hz
 *   0x00FF = 0.8 s bật / 0.8 s tắt  0x0001 = chớp ngắn 0.1 s mỗi 1.6 s
 * >>> NOTE: muốn đổi kiểu LED/còi thì sửa bảng trong showState().
 */
#include "OutputControl.h"
#include "Config.h"

namespace Output {

static volatile bool s_pumpOn = false;
static uint16_t s_patGreen = 0, s_patRed = 0, s_patBuzz = 0;
static uint8_t  s_tick = 0;
static uint8_t  s_beepSteps = 0;

static inline void wr(uint8_t pin, int onLevel, bool on) {
  digitalWrite(pin, on ? onLevel : !onLevel);
}

static void writeOutputs(uint8_t bit) {
  if (s_beepSteps) {                                   // tiếng bíp phản hồi được ưu tiên
    wr(PIN_BUZZER, BUZZER_ON_LEVEL, !(s_beepSteps & 1));
  } else {
    wr(PIN_BUZZER, BUZZER_ON_LEVEL, (s_patBuzz >> bit) & 1);
  }
  wr(PIN_LED_GREEN, LED_ON_LEVEL, (s_patGreen >> bit) & 1);
  wr(PIN_LED_RED,   LED_ON_LEVEL, (s_patRed   >> bit) & 1);
}

void begin() {
  // >>> NOTE QUAN TRỌNG: MOSFET phải ở mức NGẮT ngay từ đầu để bơm không tự chạy khi khởi động.
  pinMode(PIN_MOSFET, OUTPUT);
  digitalWrite(PIN_MOSFET, MOSFET_OFF_LEVEL);
  pinMode(PIN_LED_GREEN, OUTPUT);
  pinMode(PIN_LED_RED,   OUTPUT);
  pinMode(PIN_BUZZER,    OUTPUT);
  s_pumpOn = false;
  showState(FSM_IDLE);
}

bool pumpOn() {
  // Hàng rào an toàn lớp 2 (lớp 1 nằm trong FSM): không bao giờ đóng tải khi E-STOP đang nhấn
  if (digitalRead(PIN_ESTOP) == LOW) return false;
  digitalWrite(PIN_MOSFET, MOSFET_ON_LEVEL);           // >>> NOTE: LỆNH ĐÓNG BƠM
  s_pumpOn = true;
  return true;
}

void pumpOff() {
  digitalWrite(PIN_MOSFET, MOSFET_OFF_LEVEL);          // >>> NOTE: LỆNH NGẮT BƠM
  s_pumpOn = false;
}

bool pumpIsOn() { return s_pumpOn; }

void showState(FsmState_t s) {
  switch (s) {                       //            LED xanh   LED đỏ    Còi
    case FSM_IDLE:         s_patGreen = 0x0001; s_patRed = 0x0000; s_patBuzz = 0x0000; break; // chớp heartbeat
    case FSM_STARTING:     s_patGreen = 0x5555; s_patRed = 0x0000; s_patBuzz = 0x0000; break; // xanh nháy nhanh
    case FSM_RUNNING:      s_patGreen = 0xFFFF; s_patRed = 0x0000; s_patBuzz = 0x0000; break; // xanh sáng ổn định
    case FSM_FAULT_DRY:    s_patGreen = 0x0000; s_patRed = 0xFFFF; s_patBuzz = 0x0033; break; // đỏ + bíp-bíp
    case FSM_FAULT_BLOCK:  s_patGreen = 0x0000; s_patRed = 0xFFFF; s_patBuzz = 0x00FF; break; // đỏ + bíp dài
    case FSM_ESTOP_LOCK:   s_patGreen = 0x0000; s_patRed = 0x5555; s_patBuzz = 0xFFFF; break; // đỏ nháy + còi liên tục
    case FSM_FAULT_SENSOR: s_patGreen = 0x0000; s_patRed = 0x0F0F; s_patBuzz = 0x0101; break; // đỏ nháy chậm
  }
  writeOutputs(s_tick & 15);
}

void beep(uint8_t n) { s_beepSteps = n * 2; }

void update() {
  uint8_t bit = s_tick & 15;
  writeOutputs(bit);
  if (s_beepSteps) s_beepSteps--;
  s_tick++;
}

}  // namespace Output
