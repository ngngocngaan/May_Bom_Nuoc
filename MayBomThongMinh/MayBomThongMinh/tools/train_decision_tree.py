#!/usr/bin/env python3
"""
train_decision_tree.py — Huấn luyện Decision Tree và xuất sang C++ cho ESP32 (Mục 3.3.2-3)

Quy trình:
  1) Đặt DATA_LOG_MODE = 1 trong Config.h, nạp firmware, mở Serial Monitor (115200).
  2) Chạy bơm ở từng chế độ và gõ nhãn vào Serial: 0 = bình thường, 1 = thiếu nước, 2 = tắc nghẽn.
     Lưu toàn bộ đầu ra thành file CSV (có dòng tiêu đề u,i,p,q,pr,label).
  3) python3 tools/train_decision_tree.py du_lieu.csv
     -> ghi đè DecisionTree_model.h cạnh file .ino
  4) Đặt DT_USE_TRAINED_MODEL = 1 trong Config.h, tắt DATA_LOG_MODE, nạp lại.

Yêu cầu: pip install scikit-learn pandas numpy
"""
import argparse
import os
import sys

import numpy as np
import pandas as pd
from sklearn.metrics import classification_report, confusion_matrix
from sklearn.model_selection import train_test_split
from sklearn.tree import DecisionTreeClassifier

FEATURES = ["u", "i", "p", "q", "pr"]
C_ARGS = {"u": "u", "i": "i", "p": "p_elec", "q": "flow", "pr": "press"}
CLASS_NAME = {0: "STATE_NORMAL", 1: "STATE_DRY_RUN", 2: "STATE_BLOCKAGE"}


def export_c(clf, depth_indent=1):
    t = clf.tree_
    lines = []

    def rec(node, d):
        ind = "  " * d
        if t.children_left[node] == -1:
            cls = int(clf.classes_[int(np.argmax(t.value[node][0]))])
            lines.append(f"{ind}return {CLASS_NAME[cls]};")
        else:
            f = FEATURES[t.feature[node]]
            lines.append(f"{ind}if ({C_ARGS[f]} <= {t.threshold[node]:.4f}f) {{")
            rec(t.children_left[node], d + 1)
            lines.append(f"{ind}}} else {{")
            rec(t.children_right[node], d + 1)
            lines.append(f"{ind}}}")

    rec(0, depth_indent)
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv", help="file CSV: u,i,p,q,pr,label")
    ap.add_argument("--depth", type=int, default=4, help="độ sâu tối đa (nhỏ = nhẹ, dễ giải thích)")
    ap.add_argument("--min-leaf", type=int, default=10)
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "DecisionTree_model.h"))
    a = ap.parse_args()

    df = pd.read_csv(a.csv).dropna()
    df = df[df["label"].isin([0, 1, 2])]
    print("Số mẫu theo nhãn:\n", df["label"].value_counts().sort_index().to_string(), sep="")
    if df["label"].nunique() < 2:
        sys.exit("Cần dữ liệu của ít nhất 2 trạng thái.")

    X, y = df[FEATURES].values, df["label"].values.astype(int)
    Xtr, Xte, ytr, yte = train_test_split(X, y, test_size=0.2, stratify=y, random_state=42)
    clf = DecisionTreeClassifier(criterion="gini", max_depth=a.depth,
                                 min_samples_leaf=a.min_leaf, random_state=42)
    clf.fit(Xtr, ytr)
    pred = clf.predict(Xte)
    print("\nĐộ chính xác tập kiểm tra: %.2f%%" % (100 * (pred == yte).mean()))
    print("Ma trận nhầm lẫn (hàng=thật, cột=dự đoán):\n", confusion_matrix(yte, pred))
    print(classification_report(yte, pred, zero_division=0))
    print("Độ sâu thực tế:", clf.get_depth(), "| số lá:", clf.get_n_leaves())

    body = export_c(clf)
    header = f"""/*
 * DecisionTree_model.h — TỰ SINH bởi tools/train_decision_tree.py (đừng sửa tay)
 * Độ sâu {clf.get_depth()}, {clf.get_n_leaves()} lá, đặc trưng X = [U, I, P, Q, p]
 * Chỉ có tác dụng khi Config.h đặt DT_USE_TRAINED_MODEL = 1.
 */
#pragma once
#include "SharedTypes.h"

static inline PumpClass_t dt_predict_trained(float u, float i, float p_elec, float flow, float press) {{
  (void)u; (void)i; (void)p_elec; (void)flow; (void)press;
{body}
}}
"""
    with open(a.out, "w", encoding="utf-8") as f:
        f.write(header)
    print("Đã ghi", os.path.abspath(a.out))


if __name__ == "__main__":
    main()
