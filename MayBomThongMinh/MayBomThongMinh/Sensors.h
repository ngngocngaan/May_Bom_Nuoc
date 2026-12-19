/*
 * Sensors.h — Khối cảm biến điện – thủy lực (Mục 2.1, 3.3.1)
 *   INA219  (I2C 0x40)        -> U, I
 *   HX710B + MPS20N0040D      -> áp suất p (2 dây số, bit-bang)
 *   YF-S201 qua PCNT          -> lưu lượng Q
 * Chỉ gọi các hàm này từ Task_Sensor_Protection (Core 1).
 */
#pragma once
#include "SharedTypes.h"

namespace Sensors {
  bool begin();                     // khởi tạo I2C, INA219, HX710B, PCNT
  bool calibrateZero();             // hiệu chuẩn điểm 0 (offset dòng + áp suất). CHỈ gọi khi bơm TẮT
  void sample(SensorData &out);     // đọc đồng bộ + hiệu chuẩn + lọc. Gọi mỗi Ts = 100 ms
  bool healthy();                   // false nếu mất INA219 hoặc HX710B
  void debugLine(char *buf, size_t n);   // chuỗi raw để hiệu chuẩn
}
