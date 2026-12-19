/*
 * DecisionTree.cpp
 *
 * HAI CÁCH DÙNG:
 *  (A) Mặc định (DT_USE_TRAINED_MODEL = 0): cây viết tay dựa trên đặc tính bơm ly tâm (Mục 2.1.3):
 *        - Thiếu nước : Q giảm sâu, p giảm sâu, I giảm
 *        - Tắc đầu ra : Q giảm nhưng p TĂNG cao, I ít đổi/giảm nhẹ
 *      Ngưỡng TH_* nằm trong Config.h — chỉ là giá trị ví dụ, cần thay bằng số liệu thực nghiệm.
 *  (B) Cây đã huấn luyện (DT_USE_TRAINED_MODEL = 1): dùng file DecisionTree_model.h do
 *      tools/train_decision_tree.py sinh ra từ CSV thu thập bằng DATA_LOG_MODE.
 */
#include "DecisionTree.h"
#include "Config.h"

#if DT_USE_TRAINED_MODEL
  #include "DecisionTree_model.h"
#endif

PumpClass_t dt_predict(float u, float i, float p_elec, float flow, float press) {
#if DT_USE_TRAINED_MODEL
  return dt_predict_trained(u, i, p_elec, flow, press);
#else
  (void)u; (void)p_elec;                      // cây mặc định chưa dùng U và P
  if (flow <= TH_FLOW_1) {                    // lưu lượng ≈ 0
    if (press <= TH_PRESS_1) return STATE_DRY_RUN;     // không có nước, không có áp
    else                     return STATE_BLOCKAGE;    // không chảy nhưng áp cao => bị chặn
  } else if (flow <= TH_FLOW_2) {             // lưu lượng suy giảm
    if (press > TH_PRESS_2)  return STATE_BLOCKAGE;    // Q giảm + p tăng => tắc một phần
    if (i <= TH_CURR_1)      return STATE_DRY_RUN;     // Q giảm + dòng thấp => hút lẫn khí
    return STATE_NORMAL;
  }
  return STATE_NORMAL;                        // lưu lượng tốt
#endif
}
