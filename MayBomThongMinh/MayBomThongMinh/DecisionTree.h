/*
 * DecisionTree.h — Suy luận Decision Tree tại biên (Mục 2.2, 3.3.2-3)
 * Mô hình được biên dịch thành chuỗi if-else thuần C++: O(d), < 1 ms, không dùng thư viện ngoài.
 */
#pragma once
#include "SharedTypes.h"

// Đầu vào: vector đặc trưng X = [U, I, P, Q, p] đã hiệu chuẩn + lọc
PumpClass_t dt_predict(float u, float i, float p_elec, float flow, float press);
