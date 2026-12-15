# Smart Pump Monitoring Dashboard

Bo giao dien Web gom 3 trang HTML, 1 file CSS chung va cac module JavaScript phuc vu giao dien/Firebase.

## Cau truc thu muc

```text
smart-pump-dashboard/
├── dashboard.html              # Trang tong quan, thong so cam bien, trang thai, STOP/START
├── alert_history.html          # Trang lich su va loc su kien/canh bao
├── settings_profile.html       # Trang ho so va nguong canh bao
├── css/
│   └── style.css               # Toan bo mau sac, bo cuc, responsive
├── js/
│   ├── app.js                  # Xu ly giao dien, bieu do, loc, nut dieu khien
│   └── firebase.js             # Cau hinh va ket noi Firebase Realtime Database
└── README.md
```

## Chay giao dien

1. Giai nen bo thu muc.
2. Mo thu muc bang VS Code.
3. Cai extension **Live Server** (hoac chay mot static web server bat ky).
4. Click phai `dashboard.html` → **Open with Live Server**.
5. Khong nen mo truc tiep bang `file://`, vi cac file JavaScript su dung ES module va Firebase CDN.

Khi chua cau hinh Firebase, giao dien tu chay **che do DEMO** voi du lieu gia lap de xem bo cuc, bieu do, loc lich su va thao tac nut START/STOP. Lenh trong DEMO khong dieu khien may bom that.

## Cau hinh Firebase Realtime Database

Mo `js/firebase.js`, thay cac gia tri `YOUR_*` trong `firebaseConfig` bang Web App config lay tu Firebase Console. Kiem tra `databaseURL` cua dung Realtime Database, vi du:

```js
const firebaseConfig = {
  apiKey: "...",
  authDomain: "your-project.firebaseapp.com",
  databaseURL: "https://your-project-default-rtdb.asia-southeast1.firebasedatabase.app",
  projectId: "your-project",
  storageBucket: "your-project.appspot.com",
  messagingSenderId: "...",
  appId: "..."
};
```

### Cac vi tri doc/ghi du lieu trong Firebase

Mac dinh `DEVICE_ID = "device_01"` va root path la `pump_system/device_01`.

| Firebase path | Huong | Du lieu mong doi |
|---|---|---|
| `pump_system/device_01/latest` | ESP32/backend → Web | `current_A`, `voltage_V`, `flow_L_min`, `pressure_kPa`, `predicted_state`, `safety_state`, `wifi_online`, `timestamp` |
| `pump_system/device_01/events` | ESP32/backend → Web | Cac event co `timestamp`, `code`, `message`, `severity`, `action` |
| `pump_system/device_01/history` | ESP32/backend → Web | Cac mau do lich su |
| `pump_system/device_01/control` | Web → ESP32 | `requested_command`, `requested_mode`, `requested_at`, `request_id` |
| `pump_system/device_01/settings/thresholds` | Web → ESP32/backend | Cac nguong `max_current_A`, `min_flow_L_min`, `min_pressure_kPa`, `max_pressure_kPa` |
| `.info/connected` | Firebase SDK → Web | Trang thai ket noi Realtime Database |

### JSON mau cho node `latest`

```json
{
  "current_A": 1.25,
  "voltage_V": 12.1,
  "flow_L_min": 3.5,
  "pressure_kPa": 115.2,
  "predicted_state": "NORMAL",
  "safety_state": "RUN_NORMAL",
  "wifi_online": true,
  "timestamp": 1794373200000
}
```

Timestamp nen la Unix epoch milliseconds. Neu firmware dang gui Unix seconds, module giao dien da co xu ly ca hai dang timestamp so.

### JSON mau cho mot event

```json
{
  "timestamp": 1794373200000,
  "code": "INLET_STARVATION",
  "message": "Phat hien thieu nuoc dau vao",
  "severity": "warning",
  "action": "Da phat canh bao"
}
```

`severity` duoc chuan hoa thanh `info`, `warning` hoac `fault`.

### Lenh dieu khien

Web ghi vao `pump_system/device_01/control`. ESP32 can subscribe/theo doi node nay, doc `requested_command` va tu kiem tra dieu kien an toan truoc khi dieu khien MOSFET. Cac lenh ho tro: `START`, `STOP`, `RESET_FAULT`.

**Quan trong:** Nut STOP tren Web chi gui yeu cau lenh qua mang. Khong xem day la nut dung khan cap. E-STOP vat ly phai cat duong dieu khien/nguon tai theo thiet ke phan cung doc lap voi Wi-Fi, Firebase va ESP32.

## Bao mat

- Bat Firebase Authentication va Security Rules gioi han quyen doc/ghi theo tai khoan/thiet bi.
- Khong mo `.read` / `.write` cong khai cho toan bo database khi dua len Internet.
- Khong dua Firebase Admin private key hoac database secret vao frontend.
- Khi trien khai that, can co co che xac thuc nguoi dung va phan quyen gui lenh; phia ESP32 phai validate lenh, timestamp/nonce neu can, va kiem tra interlock an toan.

## Luu y kien truc

Bo code nay ket noi **truc tiep Firebase Realtime Database** theo yeu cau file Firebase. Neu kien truc cuoi cung cua nhom la ESP32 ↔ Mosquitto MQTT Broker ↔ Web Dashboard, can bo sung MQTT.js cho trinh duyet hoac mot backend/bridge dong bo MQTT voi Firebase. Khong nen vua ghi MQTT vua ghi Firebase ma khong xac dinh ro dau moi du lieu chinh.

`Hồ sơ người dùng` trong bản mẫu được lưu trong `localStorage` của trình duyệt, chưa phải hệ thống đăng nhập Firebase Authentication. Ngưỡng cảnh báo được lưu cục bộ và đồng bộ lên `settings/thresholds` khi Firebase đã được cấu hình.
