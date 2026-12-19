/*
 * Filters.h — Bộ lọc số (Mục 2.1.4): trung vị -> EMA
 *   Trung vị : loại gai nhiễu xung đột biến (đánh lửa cổ góp động cơ, xung ADC)
 *   EMA      : y[k] = a*x[k] + (1-a)*y[k-1]  — làm mượt, chỉ cần nhớ 1 giá trị
 * Header-only, không cấp phát động.
 */
#pragma once
#include <stdint.h>
#include <string.h>

template <uint8_t N>
class MedianFilter {
  static_assert(N >= 3 && (N % 2) == 1, "MEDIAN_WINDOW phải là số lẻ >= 3");
  float   buf_[N];
  uint8_t idx_ = 0, cnt_ = 0;
 public:
  float update(float x) {
    buf_[idx_] = x;
    idx_ = (idx_ + 1) % N;
    if (cnt_ < N) cnt_++;
    float t[N];
    memcpy(t, buf_, cnt_ * sizeof(float));
    for (uint8_t a = 1; a < cnt_; a++) {          // sắp xếp chèn (N nhỏ nên rất nhanh)
      float v = t[a]; int8_t b = a - 1;
      while (b >= 0 && t[b] > v) { t[b + 1] = t[b]; b--; }
      t[b + 1] = v;
    }
    return t[cnt_ / 2];
  }
  void reset() { idx_ = 0; cnt_ = 0; }
};

class EmaFilter {
  float a_, y_ = 0;
  bool  init_ = false;
 public:
  explicit EmaFilter(float alpha = 0.3f) : a_(alpha) {}
  float update(float x) {
    if (!init_) { y_ = x; init_ = true; }
    else        { y_ = a_ * x + (1.0f - a_) * y_; }
    return y_;
  }
  void reset() { init_ = false; }
};

// Tầng lọc nối tiếp: trung vị (khử gai) -> EMA (làm mượt)
template <uint8_t N>
class SignalFilter {
  MedianFilter<N> med_;
  EmaFilter       ema_;
 public:
  explicit SignalFilter(float alpha = 0.3f) : ema_(alpha) {}
  float update(float x) { return ema_.update(med_.update(x)); }
  void  reset()         { med_.reset(); ema_.reset(); }
};
