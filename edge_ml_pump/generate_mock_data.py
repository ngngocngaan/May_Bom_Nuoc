#Tao du lieu CSV gia lap
import os
import numpy as np
import pandas as pd

def generate_mock_csv(output_path="data/mock_pump_data.csv", seed=42):
    os.makedirs(os.path.dirname(output_path), exist_ok=True)
    np.random.seed(seed)

    rows = []
    Ts_ms = 100
    samples_per_session = 300  # 30 giây mỗi phiên @ 10 Hz

    # Thông số vật lý giả lập theo đặc tính bơm 12V - 16.8W:
    # (label, u_mean, u_std, i_mean, i_std, q_mean, q_std, p_mean, p_std)
    configs = [
        (0, 12.00, 0.08, 1.40, 0.05, 7.50, 0.35, 14.5, 0.7),  # 0: NORMAL
        (1, 12.25, 0.08, 0.55, 0.07, 0.60, 0.45,  1.5, 0.5),  # 1: DRY_RUN (chạy khô)
        (2, 12.05, 0.08, 1.25, 0.06, 2.00, 0.75, 31.5, 1.8),  # 2: BLOCKAGE (tắc một phần < 40 kPa)
    ]

    session_id = 1
    for label, u_m, u_s, i_m, i_s, q_m, q_s, p_m, p_s in configs:
        for _ in range(5):  # 5 phiên độc lập mỗi trạng thái -> tổng 15 phiên
            s_q_off = np.random.uniform(-0.5, 0.5)
            s_p_off = np.random.uniform(-1.5, 1.5)
            s_i_off = np.random.uniform(-0.04, 0.04)

            for k in range(samples_per_session):
                u = np.random.normal(u_m, u_s)
                i = max(0.0, np.random.normal(i_m + s_i_off, i_s))
                q = max(0.0, np.random.normal(q_m + s_q_off, q_s))
                p = max(0.0, np.random.normal(p_m + s_p_off, p_s))

                # Giả lập gai nhiễu xung chuyển mạch (~3%) và nhiễu bọt khí lưu lượng (~4%)
                if np.random.rand() < 0.03:
                    i = max(0.0, i + np.random.choice([-0.4, 0.5]))
                if np.random.rand() < 0.04:
                    q = max(0.0, q + np.random.uniform(-1.5, 2.5))

                rows.append([
                    k * Ts_ms,
                    session_id,
                    round(u, 3),
                    round(i, 3),
                    round(q, 3),
                    round(p, 3),
                    label
                ])
            session_id += 1

    df = pd.DataFrame(rows, columns=["timestamp_ms", "session_id", "u", "i", "q", "p", "label"])
    df.to_csv(output_path, index=False)
    print(f"[OK] Đã tạo {len(df)} mẫu ({session_id - 1} phiên) tại: {output_path}")

if __name__ == "__main__":
    generate_mock_csv()