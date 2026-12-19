/*
 * DecisionTree_model.h — FILE NÀY SẼ BỊ GHI ĐÈ bởi tools/train_decision_tree.py
 * Bên dưới là nội dung mẫu (cùng cấu trúc với file do Python sinh ra) để sketch luôn biên dịch được.
 * Chỉ có tác dụng khi Config.h đặt DT_USE_TRAINED_MODEL = 1.
 */
#pragma once
#include "SharedTypes.h"

static inline PumpClass_t dt_predict_trained(float u, float i, float p_elec, float flow, float press) {
  (void)u; (void)i; (void)p_elec;
  if (flow <= 1.0000f) {
    if (press <= 8.0000f) {
      return STATE_DRY_RUN;
    } else {
      return STATE_BLOCKAGE;
    }
  } else {
    if (press <= 24.0000f) {
      return STATE_NORMAL;
    } else {
      return STATE_BLOCKAGE;
    }
  }
}
