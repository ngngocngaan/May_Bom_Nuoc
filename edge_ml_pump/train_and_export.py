# Xử lý, huấn luyện AI và xuất code C/C++ cho ESP32
import os
import numpy as np
import pandas as pd
from sklearn.tree import DecisionTreeClassifier, _tree, export_text
from sklearn.model_selection import GroupShuffleSplit
from sklearn.metrics import accuracy_score, classification_report, confusion_matrix

# 1. Bộ lọc số nhân quả (khớp logic thời gian thực trên ESP32)
def causal_median_filter(arr, window=3):
    out = np.zeros_like(arr, dtype=float)
    for idx in range(len(arr)):
        start = max(0, idx - window + 1)
        out[idx] = np.median(arr[start:idx + 1])
    return out

def causal_ema_filter(arr, alpha=0.25):
    out = np.zeros_like(arr, dtype=float)
    out[0] = arr[0]
    for idx in range(1, len(arr)):
        out[idx] = alpha * arr[idx] + (1.0 - alpha) * out[idx - 1]
    return out

def preprocess_data(csv_path, median_win=3, ema_alpha=0.25, warmup_samples=9):
    df = pd.read_csv(csv_path)
    df = df.dropna().reset_index(drop=True)

    filtered_sessions = []
    for sid, group in df.groupby("session_id", sort=False):
        g = group.sort_values("timestamp_ms").copy()
        for col in ["u", "i", "q", "p"]:
            med = causal_median_filter(g[col].values, window=median_win)
            g[col] = causal_ema_filter(med, alpha=ema_alpha)

        # Bỏ 9 mẫu quá độ đầu phiên (3*tau = 0.9s)
        if len(g) > warmup_samples:
            g = g.iloc[warmup_samples:].copy()

        # Tính công suất điện P = U * I
        g["p_elec"] = g["u"] * g["i"]
        filtered_sessions.append(g)

    return pd.concat(filtered_sessions, ignore_index=True)

# 2. Hàm xuất cây quyết định sang mã nguồn C/C++ tĩnh
def export_to_cpp(tree_model, cpp_feature_names, class_names, header_path):
    os.makedirs(os.path.dirname(header_path), exist_ok=True)
    tree_ = tree_model.tree_
    feat_name = [
        cpp_feature_names[i] if i != _tree.TREE_UNDEFINED else "undefined"
        for i in tree_.feature
    ]

    lines = [
        "// File được sinh tự động bởi train_and_export.py",
        "#ifndef DECISION_TREE_MODEL_H",
        "#define DECISION_TREE_MODEL_H\n",
        "typedef enum {",
    ]
    for idx, cname in enumerate(class_names):
        comma = "," if idx < len(class_names) - 1 else ""
        lines.append(f"    {cname} = {idx}{comma}")
    lines.append("} PumpClass_t;\n")
    lines.append("static inline PumpClass_t dt_predict(float u, float i, float p_elec, float flow, float press) {")

    def recurse(node, depth):
        indent = "    " * depth
        if tree_.feature[node] != _tree.TREE_UNDEFINED:
            name = feat_name[node]
            threshold = tree_.threshold[node]
            lines.append(f"{indent}if ({name} <= {threshold:.4f}f) {{")
            recurse(tree_.children_left[node], depth + 1)
            lines.append(f"{indent}}} else {{")
            recurse(tree_.children_right[node], depth + 1)
            lines.append(f"{indent}}}")
        else:
            class_idx = int(np.argmax(tree_.value[node][0]))
            n_samples = int(tree_.n_node_samples[node])
            lines.append(f"{indent}return {class_names[class_idx]}; // samples={n_samples}")

    recurse(0, 1)
    lines.append("}\n")
    lines.append("#endif // DECISION_TREE_MODEL_H")

    cpp_code = "\n".join(lines)
    with open(header_path, "w", encoding="utf-8") as f:
        f.write(cpp_code)
    return cpp_code

# 3. Kiểm chứng logic xuất ra C++ so với scikit-learn
def verify_cpp_equivalence(tree_model, X_test, y_pred_sklearn):
    tree_ = tree_model.tree_
    cpp_preds = []
    for row in X_test:
        row_f32 = np.float32(row)
        node = 0
        while tree_.feature[node] != _tree.TREE_UNDEFINED:
            feat_idx = tree_.feature[node]
            thresh_f32 = np.float32(f"{tree_.threshold[node]:.4f}")
            if row_f32[feat_idx] <= thresh_f32:
                node = tree_.children_left[node]
            else:
                node = tree_.children_right[node]
        cpp_preds.append(int(np.argmax(tree_.value[node][0])))
    match_rate = np.mean(np.array(cpp_preds) == y_pred_sklearn) * 100.0
    print(f"[KIỂM CHỨNG] Độ tương đồng dự đoán Python vs C++ (float32): {match_rate:.2f}%")

def main():
    csv_file = "data/mock_pump_data.csv"
    header_file = "output/decision_tree_model.h"

    df_clean = preprocess_data(csv_file, median_win=3, ema_alpha=0.25, warmup_samples=9)

    feature_cols = ["u", "i", "p_elec", "q", "p"]
    cpp_feature_names = ["u", "i", "p_elec", "flow", "press"]
    class_names = ["STATE_NORMAL", "STATE_DRY_RUN", "STATE_BLOCKAGE"]

    X = df_clean[feature_cols].values
    y = df_clean["label"].values
    groups = df_clean["session_id"].values

    gss = GroupShuffleSplit(n_splits=1, test_size=0.25, random_state=42)
    train_idx, test_idx = next(gss.split(X, y, groups))

    X_train, y_train = X[train_idx], y[train_idx]
    X_test, y_test = X[test_idx], y[test_idx]

    print(f"Số phiên Train: {len(np.unique(groups[train_idx]))} | Số phiên Test: {len(np.unique(groups[test_idx]))}")

    clf = DecisionTreeClassifier(
        criterion="gini",
        max_depth=4,
        min_samples_leaf=5,
        random_state=42
    )
    clf.fit(X_train, y_train)

    y_pred = clf.predict(X_test)
    acc = accuracy_score(y_test, y_pred) * 100.0
    print(f"\n=== KẾT QUẢ ĐÁNH GIÁ TRÊN TẬP KIỂM THỬ ===")
    print(f"Độ chính xác tổng thể (Accuracy): {acc:.2f}% (Mục tiêu >= 90%)")
    print("\nBáo cáo chi tiết từng lớp:")
    print(classification_report(y_test, y_pred, target_names=class_names, digits=4))
    print("Ma trận nhầm lẫn (Confusion Matrix):")
    print(confusion_matrix(y_test, y_pred))

    print("\n=== CẤU TRÚC CÂY QUYẾT ĐỊNH ===")
    print(export_text(clf, feature_names=cpp_feature_names))

    cpp_code = export_to_cpp(clf, cpp_feature_names, class_names, header_file)
    verify_cpp_equivalence(clf, X_test, y_pred)
    print(f"\n[OK] Đã xuất mã nguồn C/C++ tại: {header_file}\n")
    print(cpp_code)

if __name__ == "__main__":
    main()