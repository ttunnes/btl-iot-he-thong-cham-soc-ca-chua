# Hệ Thống Giám Sát và Tưới Cà Chua Thông Minh (IoT & AI)

Hệ thống nông nghiệp thông minh kết hợp **ESP32-CAM**, cảm biến môi trường, **FastAPI** và mô hình học sâu **Keras/TensorFlow** để tự động nhận diện giai đoạn sinh trưởng của cây cà chua, điều chỉnh ngưỡng độ ẩm mục tiêu theo từng giai đoạn và vận hành tưới tiêu an toàn (kể cả khi mất kết nối mạng).

---

## Tính năng nổi bật

* **Phân loại giai đoạn sinh trưởng bằng AI (`tomato_best.keras`):** Tự động nhận diện 3 giai đoạn của cây cà chua từ ảnh chụp OV3660 và áp dụng ngưỡng độ ẩm động:
  * **Cây con (`seedling`):** Ngưỡng mục tiêu **65%**
  * **Ra hoa (`flowering`):** Ngưỡng mục tiêu **70%**
  * **Ra quả (`fruiting`):** Ngưỡng mục tiêu **75%**
  * **Chưa xác định (`unknown`, độ tin cậy < 50%):** Áp dụng ngưỡng an toàn **65%**
* **Máy trạng thái tưới nhiều nhịp (`IDLE → PUMPING → SOAKING`):**
  * **Tự động (chu kỳ 2 giờ):** Bơm **5 giây/nhịp**, nghỉ **5 giây** để nước ngấm rồi đo lại đất, tối đa **3 nhịp/phiên**. Sau khi xong sẽ khóa tự động cho tới chu kỳ 2 giờ kế tiếp.
  * **Thủ công (từ Web Dashboard):** Bơm **15 giây/nhịp**, nghỉ **5 giây**, tối đa **3 nhịp** (nếu đất đã đạt/gần ngưỡng sẽ tự chạy 1 nhịp đơn 15 giây rồi dừng).
* **Bảo vệ chống cháy bơm & lọc nhiễu siêu âm (Bể nước cao 2m):**
  * Hiệu chuẩn đầu đo siêu âm chống nước `AJ-SR04M` cho bể cao **200 cm** (`TANK_FULL_CM = 20 cm`, `TANK_EMPTY_CM = 200 cm`, ngưỡng cạn `≤ 15%`).
  * Bỏ qua **1,5 giây đầu** lúc bơm khởi động (`Grace Period`), đo lặp 3 lần/mẫu, lọc bỏ mẫu nhiễu `-1.0` và chỉ ngắt khẩn cấp khi đo thấp **4 lần liên tiếp**.
* **Khắc phục dòng giữ Relay 5V bằng Diode `1N4007` (DIP):** Mắc nối tiếp diode trên dây tín hiệu `IN` kết hợp điều khiển chân `IO14` ở chế độ `INPUT` (tắt) / `OUTPUT LOW` (bật) giúp triệt tiêu hoàn toàn dòng rò 5V→3.3V.
* **Cơ chế chịu lỗi Offline & Đồng bộ bù (PSRAM Queue):**
  * Tự nối lại Wi-Fi mỗi 5 giây mà không làm gián đoạn máy trạng thái tưới.
  * Đồng bộ giờ thực từ Server (`server_epoch`, múi giờ UTC+7) không cần Internet ngoài.
  * Khi mất mạng/mất Server vào chu kỳ 2 giờ, ESP32 lưu tối đa **12 bản ghi** (ảnh JPEG + cảm biến + thời gian thực) vào **PSRAM** và dùng giai đoạn cây cũ để tự tưới; khi có mạng trở lại sẽ tự đẩy bù lên SQLite đúng thứ tự thời gian.
* **Web Dashboard trực quan:**
  * Nút điều khiển **Bật / Tắt máy bơm gộp duy nhất** tự động đổi trạng thái và hiện thông báo khi cơ chế tưới kết thúc (polling trạng thái mỗi 3s, lịch sử mỗi 10s).
  * Tính năng **Chọn ảnh thay thế (Demo AI)** ghi đè trực tiếp ảnh và kết quả phân loại lên bản ghi thu thập mới nhất mà không sinh dòng lịch sử thừa.

---

## Kiến trúc hệ thống

```text
[Cảm biến & Chấp hành]          [Tầng biên - Edge]             [Backend Server]              [Frontend]
  • Camera OV3660     <--GPIO-->   ESP32-CAM-MB       <--Wi-Fi-->   FastAPI (Port 3000)   <--REST--> Web Dashboard
  • HW-080 (Đất)                   • HTTP Server :80    HTTP        • Keras AI Model                 (index.html)
  • AJ-SR04M (Bể 2m)               • State Machine                  • SQLite Database
  • Relay 5V + 1N4007              • PSRAM Queue                    • /uploads/*.jpg
  • Máy bơm DC (nguồn rời)
```

---

## 🔌 Phần cứng & Sơ đồ đấu nối

| Linh kiện | Chân kết nối trên ESP32-CAM | Ghi chú kỹ thuật |
| :--- | :--- | :--- |
| **Cảm biến độ ẩm đất HW-080** | `DO` → **GPIO 13** | `HIGH`: Đất khô (35%) \| `LOW`: Đất ẩm (80%) |
| **Siêu âm chống nước AJ-SR04M** | `TRIG` → **GPIO 2**, `ECHO` → **GPIO 15** | Đo mực nước bể cao 2m (tầm đo 20–200 cm) |
| **Module Relay 5V (Active LOW)** | `IN` → **Diode 1N4007 (DIP)** → **GPIO 14** | Đầu có vạch bạc (Cathode) quay về **GPIO 14**, đầu đen (Anode) quay về **IN** |
| **Camera TY-OV3660** | Cổng FPC mặc định (`PWDN` = **GPIO 32**) | Tự động reset cứng nguồn camera khi khởi động |
| **Máy bơm nước DC** | Qua tiếp điểm `COM / NO` của Relay | Cấp bằng bộ nguồn rời độc lập (nên gắn thêm diode chống nhiễu song song 2 cực bơm) |

---

## Cấu trúc thư mục dự án

```text
btl-iot-he-thong-cham-soc-ca-chua/
├── scrip_esp32-cam/
│   └── scrip_esp32-cam.ino      # Firmware cho ESP32-CAM-MB (Arduino IDE)
├── app/
│   ├── main.py                  # Backend FastAPI, AI Keras, SQLite & REST API
│   ├── index.html               # Giao diện Web Dashboard
│   ├── tomato_best.keras        # Mô hình AI phân loại 3 giai đoạn cà chua
│   ├── tomato_history.db        # Cơ sở dữ liệu SQLite (tự tạo khi chạy)
│   ├── requirements.txt         # Danh sách thư viện Python
│   └── uploads/                 # Thư mục lưu ảnh lịch sử chụp & ảnh thay thế
└── README.md
```

---

##  Hướng dẫn cài đặt và chạy hệ thống

### 1. Chạy Backend Server (FastAPI + AI)

Yêu cầu: Python 3.9+

```bash
cd app
python -m venv .venv

# Kích hoạt môi trường ảo (Windows PowerShell)
.venv\Scripts\Activate.ps1

# Cài đặt thư viện
pip install -r requirements.txt

# Khởi chạy máy chủ (mặc định cổng 3000, đã tắt access_log cho gọn terminal)
python main.py
```

Sau khi chạy thành công, mở trình duyệt tại địa chỉ: **`http://localhost:3000`**

### 2. Nạp Firmware cho ESP32-CAM-MB

1. Mở file `scrip_esp32-cam/scrip_esp32-cam.ino` bằng **Arduino IDE**.
2. Cập nhật thông tin Wi-Fi Hotspot/LAN và địa chỉ IP máy chủ ở đầu file:
   ```cpp
   const char* ssid       = "TEN_WIFI_CUA_BAN";
   const char* password   = "MAT_KHAU_WIFI";
   const char* serverHost = "192.168.137.1"; // IP máy tính chạy main.py
   const int   serverPort = 3000;
   ```
3. Chọn Board **AI Thinker ESP32-CAM**, chọn đúng cổng **COM**, bấm **Upload**.
4. Mở **Serial Monitor (115200 baud)** và nhấn nút **RST** trên đế mạch 1 lần để ESP32 kết nối Wi-Fi và đăng ký IP với Server.

---

## 📡 Danh sách REST API chính

| Phương thức | Endpoint | Mô tả |
| :--- | :--- | :--- |
| `POST` | `/api/device/register` | ESP32 đăng ký IP và nhận `server_epoch` để đồng bộ đồng hồ nội bộ |
| `POST` | `/api/analyze` | ESP32 gửi ảnh + cảm biến định kỳ 2h (hỗ trợ `is_offline_sync=1` và `recorded_at`) |
| `POST` | `/api/device/watering-done` | ESP32 báo hoàn tất phiên tưới để Dashboard đổi nút và hiện thông báo |
| `POST` | `/api/device/alert` | ESP32 gửi cảnh báo khẩn cấp khi mực nước bể 2m chạm ngưỡng cạn |
| `GET` | `/api/status` | Lấy trạng thái hiện tại của cảm biến, AI và máy bơm |
| `GET` | `/api/history?page=1&limit=10` | Lấy lịch sử hoạt động phân trang, sắp xếp theo thời gian thực |
| `POST` | `/api/control/check` | Yêu cầu ESP32 chụp ảnh và đọc cảm biến ngay lập tức |
| `POST` | `/api/control/pump/{on\|off}` | Gửi lệnh bật (15s/nhịp) hoặc tắt máy bơm tức thời |
| `POST` | `/api/control/replace-image` | Tải ảnh demo, phân loại AI, đồng bộ giai đoạn xuống ESP32 và ghi đè bản ghi mới nhất |

---

## 👨‍💻 Thông tin tác giả

* **Sinh viên thực hiện:** Bùi Trần Thanh Tùng — MSV: `B23DCCN896`
* **Đơn vị:** Khoa Công nghệ Thông tin 1 — Học viện Công nghệ Bưu chính Viễn thông (PTIT)
* **Môn học:** IoT và Ứng dụng
