/*
 * InputControl.cpp
 *
 * ISR_ESTOP (Bảng 3.4): ngắt cạnh xuống trên GPIO32
 *   - Ngắt GPIO25 (tắt MOSFET) NGAY trong ISR — thời gian đáp ứng vài µs, << 50 ms
 *   - Bật luôn LED đỏ + còi trong ISR
 *   - Gửi Task Notification cho Task_Sensor_Protection để FSM khóa trạng thái ESTOP_LOCK
 * ISR chỉ ghi thanh ghi GPIO (inline) nên chạy được cả khi Flash cache đang bị tắt (ghi NVS ở Core 0).
 */
#include "InputControl.h"
#include "Config.h"
#include "soc/gpio_struct.h"
#include "hal/gpio_ll.h"

namespace InputControl {

static TaskHandle_t s_task = nullptr;
static uint8_t      s_releasedCnt = 0;
// nút chức năng
static bool     s_wasDown = false, s_longFired = false;
static uint32_t s_pressStart = 0;
static volatile ButtonEvent_t s_event = BTN_NONE;

// >>> NOTE: ISR phải có IRAM_ATTR. KHÔNG dùng Serial/delay/malloc trong ISR.
static void IRAM_ATTR isrEstop() {
  gpio_ll_set_level(&GPIO, (gpio_num_t)PIN_MOSFET,    MOSFET_OFF_LEVEL);   // 1) cắt tải tức thì
  gpio_ll_set_level(&GPIO, (gpio_num_t)PIN_LED_RED,   LED_ON_LEVEL);       // 2) cảnh báo tại chỗ
  gpio_ll_set_level(&GPIO, (gpio_num_t)PIN_BUZZER,    BUZZER_ON_LEVEL);
  BaseType_t woken = pdFALSE;                                              // 3) báo cho tác vụ bảo vệ
  if (s_task) xTaskNotifyFromISR(s_task, NOTIFY_ESTOP, eSetBits, &woken);
  // Không gọi portYIELD_FROM_ISR: tác vụ bảo vệ chạy theo chu kỳ 100 ms nên sẽ nhận bit ở chu kỳ kế tiếp
  // (ngõ ra đã được cắt xong từ bước 1, nên không có độ trễ về an toàn).
}

void begin(TaskHandle_t protectionTask) {
  s_task = protectionTask;
  pinMode(PIN_ESTOP,  INPUT_PULLUP);                   // nút nối xuống GND khi nhấn
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_ESTOP), isrEstop, FALLING);   // >>> NOTE: ngắt cứng E-STOP
}

bool estopPressed() { return digitalRead(PIN_ESTOP) == LOW; }

bool estopReleasedStable() { return s_releasedCnt >= ESTOP_RELEASE_CYCLES; }

void update(uint32_t nowMs) {
  // ---- debounce nhả E-STOP ----
  if (estopPressed()) s_releasedCnt = 0;
  else if (s_releasedCnt < 255) s_releasedCnt++;

  // ---- nút chức năng ----
  bool down = (digitalRead(PIN_BUTTON) == LOW);
  if (down) {
    if (!s_wasDown) { s_pressStart = nowMs; s_longFired = false; }
    else if (!s_longFired && (nowMs - s_pressStart) >= BTN_LONG_MS) {
      s_longFired = true;
      s_event = BTN_LONG;                              // >>> NOTE: giữ >= 5 s => mở Captive Portal
    }
  } else if (s_wasDown) {
    uint32_t held = nowMs - s_pressStart;
    if (!s_longFired && held < BTN_SHORT_MAX_MS) s_event = BTN_SHORT;   // nhấn nhả < 2 s
    // 2 s <= held < 5 s : bỏ qua (tránh bấm nhầm)
  }
  s_wasDown = down;
}

ButtonEvent_t pollButton() {
  ButtonEvent_t e = s_event;
  s_event = BTN_NONE;
  return e;
}

}  // namespace InputControl
