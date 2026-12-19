/*
 * Sensors.cpp — Đọc, hiệu chuẩn và lọc cảm biến
 *
 * Chu trình mỗi Ts (Mục 3.3.2-1):
 *   1) Đọc INA219 (U, I) – HX710B (p) – PCNT (xung -> Q)
 *   2) Hiệu chuẩn (offset/gain) rồi lọc trung vị -> EMA
 *   3) Tính P = U*I từ giá trị đã lọc
 */
#include "Sensors.h"
#include "Config.h"
#include "Filters.h"
#include <Wire.h>
#include <Adafruit_INA219.h>
#include "esp_timer.h"
#include "esp_idf_version.h"

// ---------------------------------------------------------------------
// PCNT: IDF >= 5 (Arduino-ESP32 3.x) dùng driver mới; IDF 4.x (Arduino-ESP32 2.x) dùng driver cũ
// ---------------------------------------------------------------------
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
  #include "driver/pulse_cnt.h"
  static pcnt_unit_handle_t s_pcnt = nullptr;
#else
  #include "driver/pcnt.h"
  #define PCNT_UNIT_USED PCNT_UNIT_0
#endif

namespace Sensors {

// ===== trạng thái nội bộ =====
static Adafruit_INA219 s_ina(INA219_ADDR);
static bool    s_inaInit    = false;   // INA219 khởi tạo được lúc boot
static bool    s_inaPresent = false;   // INA219 còn phản hồi ở chu kỳ vừa rồi
static float   s_iOffset    = 0.0f;    // offset dòng (A) đo lúc bơm tắt
static int32_t s_hxRaw      = 0;       // giá trị 24-bit gần nhất
static int32_t s_hxOffset   = 0;       // offset áp suất (đếm) lúc áp suất khí quyển
static uint8_t s_hxStale    = 0;       // số chu kỳ liên tiếp không có dữ liệu mới
static int64_t s_tPrev      = 0;       // mốc thời gian chu kỳ trước (µs)
static int     s_lastPulses = 0;

static SignalFilter<MEDIAN_WINDOW> s_fU(EMA_ALPHA_ELEC);
static SignalFilter<MEDIAN_WINDOW> s_fI(EMA_ALPHA_ELEC);
static SignalFilter<MEDIAN_WINDOW> s_fQ(EMA_ALPHA_FLOW);
static SignalFilter<MEDIAN_WINDOW> s_fP(EMA_ALPHA_PRESS);

static portMUX_TYPE s_hxMux = portMUX_INITIALIZER_UNLOCKED;

// =====================================================================
// HX710B — giao tiếp 2 dây (bit-bang)
// =====================================================================
// >>> NOTE: SCK ở mức CAO > 60 µs thì HX710B vào chế độ ngủ. Vì vậy cả khung 24+N xung được
//     đọc trong vùng găng (tắt ngắt Core 1 ≈ 60–100 µs) để Wi-Fi/ISR khác không chen vào giữa.
static bool hxReady() { return digitalRead(PIN_HX_DOUT) == LOW; }

static bool hxReadRaw(int32_t &out) {
  if (!hxReady()) return false;
  uint32_t v = 0;
  portENTER_CRITICAL(&s_hxMux);
  for (uint8_t b = 0; b < 24; b++) {
    digitalWrite(PIN_HX_SCK, HIGH);
    delayMicroseconds(1);
    v = (v << 1) | (uint32_t)digitalRead(PIN_HX_DOUT);
    digitalWrite(PIN_HX_SCK, LOW);
    delayMicroseconds(1);
  }
  for (uint8_t e = 0; e < HX_EXTRA_PULSES; e++) {      // xung thêm: chọn kênh/tốc độ cho lần đọc kế
    digitalWrite(PIN_HX_SCK, HIGH);
    delayMicroseconds(1);
    digitalWrite(PIN_HX_SCK, LOW);
    delayMicroseconds(1);
  }
  portEXIT_CRITICAL(&s_hxMux);
  if (v & 0x800000UL) v |= 0xFF000000UL;               // mở rộng dấu 24-bit bù 2
  out = (int32_t)v;
  return true;
}

// Chờ tối đa timeoutMs cho đến khi có dữ liệu mới (HX710B chạy 10 Hz ≈ Ts nên có thể lệch pha)
static bool hxReadWait(int32_t &out, uint32_t timeoutMs) {
  uint32_t t0 = millis();
  do {
    if (hxReadRaw(out)) return true;
    vTaskDelay(1);
  } while (millis() - t0 < timeoutMs);
  return false;
}

// =====================================================================
// PCNT — đếm xung YF-S201 độc lập CPU (có Glitch Filter phần cứng)
// =====================================================================
static bool flowInit() {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
  pcnt_unit_config_t ucfg = {};
  ucfg.high_limit = 32767;
  ucfg.low_limit  = -32768;
  if (pcnt_new_unit(&ucfg, &s_pcnt) != ESP_OK) return false;

  pcnt_glitch_filter_config_t fcfg = {};
  fcfg.max_glitch_ns = FLOW_PCNT_GLITCH_NS;             // >>> NOTE: bộ lọc nhiễu xung phần cứng
  pcnt_unit_set_glitch_filter(s_pcnt, &fcfg);

  pcnt_chan_config_t ccfg = {};
  ccfg.edge_gpio_num  = PIN_FLOW_PCNT;
  ccfg.level_gpio_num = -1;
  pcnt_channel_handle_t ch = nullptr;
  if (pcnt_new_channel(s_pcnt, &ccfg, &ch) != ESP_OK) return false;
  // đếm cạnh LÊN, bỏ qua cạnh XUỐNG => 1 xung = 1 đếm
  pcnt_channel_set_edge_action(ch, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD);
  pcnt_unit_enable(s_pcnt);
  pcnt_unit_clear_count(s_pcnt);
  pcnt_unit_start(s_pcnt);
  return true;
#else
  pcnt_config_t c = {};
  c.pulse_gpio_num = PIN_FLOW_PCNT;
  c.ctrl_gpio_num  = PCNT_PIN_NOT_USED;
  c.channel        = PCNT_CHANNEL_0;
  c.unit           = PCNT_UNIT_USED;
  c.pos_mode       = PCNT_COUNT_INC;                    // cạnh lên: +1
  c.neg_mode       = PCNT_COUNT_DIS;                    // cạnh xuống: bỏ qua
  c.lctrl_mode     = PCNT_MODE_KEEP;
  c.hctrl_mode     = PCNT_MODE_KEEP;
  c.counter_h_lim  = 32767;
  c.counter_l_lim  = -32768;
  if (pcnt_unit_config(&c) != ESP_OK) return false;
  uint16_t filt = (uint16_t)min(1023UL, (unsigned long)FLOW_PCNT_GLITCH_NS * 80UL / 1000UL);  // chu kỳ APB 80 MHz
  pcnt_set_filter_value(PCNT_UNIT_USED, filt);
  pcnt_filter_enable(PCNT_UNIT_USED);
  pcnt_counter_pause(PCNT_UNIT_USED);
  pcnt_counter_clear(PCNT_UNIT_USED);
  pcnt_counter_resume(PCNT_UNIT_USED);
  return true;
#endif
}

// Đọc số xung tích lũy rồi RESET thanh ghi đếm về 0 cho chu kỳ mới (đúng Mục 3.3.2-1)
// (có thể mất tối đa 1 xung nếu xung đến đúng khoảng giữa lệnh đọc và lệnh xóa – không đáng kể)
static int flowReadAndClear() {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
  int v = 0;
  pcnt_unit_get_count(s_pcnt, &v);
  pcnt_unit_clear_count(s_pcnt);
  return v;
#else
  int16_t v = 0;
  pcnt_get_counter_value(PCNT_UNIT_USED, &v);
  pcnt_counter_clear(PCNT_UNIT_USED);
  return (int)v;
#endif
}

// =====================================================================
// I2C: kiểm tra INA219 còn trên bus không (phát hiện đứt dây / mất cảm biến)
// =====================================================================
static bool inaPing() {
  Wire.beginTransmission(INA219_ADDR);
  return Wire.endTransmission() == 0;
}

// =====================================================================
// API công khai
// =====================================================================
bool begin() {
  // --- I2C + INA219 ---
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(I2C_FREQ_HZ);
  Wire.setTimeOut(20);                                  // ms – tránh treo bus làm đứng Core 1
  s_inaInit = s_ina.begin(&Wire);
  if (s_inaInit) {
    s_ina.setCalibration_32V_2A();                      // >>> NOTE: shunt 0.1 ohm, đo tới ~3.2 A, bus tới 32 V
  }
  s_inaPresent = s_inaInit;

  // --- HX710B ---
  pinMode(PIN_HX_SCK, OUTPUT);
  digitalWrite(PIN_HX_SCK, LOW);                        // SCK thấp = hoạt động
  pinMode(PIN_HX_DOUT, INPUT);

  // --- PCNT (lưu lượng) ---
  bool flowOk = flowInit();

  Serial.printf("[SENS] INA219:%s  PCNT:%s\n", s_inaInit ? "OK" : "KHONG THAY", flowOk ? "OK" : "LOI");
  return s_inaInit && flowOk;
}

bool calibrateZero() {
  // Gọi khi bơm tắt: áp suất = khí quyển, dòng ≈ 0  => lấy làm điểm 0 (offset)
  double sumI = 0, sumHx = 0;
  uint8_t nI = 0, nHx = 0;
  for (uint8_t k = 0; k < ZERO_SAMPLES; k++) {
    if (inaPing()) { sumI += s_ina.getCurrent_mA() / 1000.0f; nI++; }
    int32_t raw;
    if (hxReadWait(raw, 150)) { sumHx += raw; nHx++; }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  if (nI)  s_iOffset  = (float)(sumI / nI);
  if (nHx) s_hxOffset = (int32_t)(sumHx / nHx);
  s_fU.reset(); s_fI.reset(); s_fQ.reset(); s_fP.reset();
  flowReadAndClear();
  s_tPrev = 0;
  Serial.printf("[SENS] Zero: I_offset=%.4f A, HX_offset=%ld (%u/%u mau)\n",
                s_iOffset, (long)s_hxOffset, nI, nHx);
  return nI > 0 && nHx > 0;
}

void sample(SensorData &out) {
  // ---- thời gian thực giữa 2 lần lấy mẫu (để tính tần số xung chính xác) ----
  int64_t now = esp_timer_get_time();
  float dt = (s_tPrev == 0) ? (SAMPLE_PERIOD_MS / 1000.0f) : (float)(now - s_tPrev) / 1e6f;
  s_tPrev = now;
  if (dt < 0.02f) dt = 0.02f;

  // ---- 1) INA219 ----
  float u = 0, i = 0;
  s_inaPresent = s_inaInit && inaPing();
  if (s_inaPresent) {
    u = s_ina.getBusVoltage_V() * CAL_U_GAIN + CAL_U_OFFSET;
    i = (s_ina.getCurrent_mA() / 1000.0f - s_iOffset) * CAL_I_GAIN;
    if (i < 0) i = 0;
  }

  // ---- 2) HX710B (áp suất, kPa) ----
  int32_t raw;
  if (hxReadWait(raw, HX_WAIT_READY_MS)) { s_hxRaw = raw; s_hxStale = 0; }
  else if (s_hxStale < 255)              { s_hxStale++; }
  float pr = (float)(s_hxRaw - s_hxOffset) * PRESS_KPA_PER_COUNT;

  // ---- 3) PCNT (lưu lượng, L/phút):  f = N/dt ; Q = f / K ----
  s_lastPulses = flowReadAndClear();
  float f = (float)s_lastPulses / dt;
  float q = (f / FLOW_K_HZ_PER_LPM) * FLOW_CAL_GAIN;

  // ---- 4) Lọc: trung vị -> EMA ----
  out.u  = s_fU.update(u);
  out.i  = s_fI.update(i);
  out.q  = s_fQ.update(q);
  out.pr = s_fP.update(pr);
  out.p  = out.u * out.i;                               // P = U*I (từ giá trị đã lọc)
  out.valid = healthy();
}

bool healthy() {
  return s_inaPresent && (s_hxStale < HX_STALE_LIMIT);
}

void debugLine(char *buf, size_t n) {
  snprintf(buf, n, "hxRaw=%ld hxOff=%ld pulses=%d ina=%d stale=%u",
           (long)s_hxRaw, (long)s_hxOffset, s_lastPulses, (int)s_inaPresent, s_hxStale);
}

}  // namespace Sensors
