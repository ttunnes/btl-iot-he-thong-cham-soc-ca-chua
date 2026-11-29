# Hệ Thống Giám Sát và Tưới Cà Chua Thông Minh (IoT & AI)

Hệ thống nông nghiệp thông minh kết hợp vi điều khiển **ESP32-CAM**, cảm biến môi trường, máy chủ **FastAPI** và mô hình học sâu **Keras/TensorFlow**. Hệ thống tự động nhận diện giai đoạn sinh trưởng của cây cà chua qua hình ảnh, điều chỉnh ngưỡng độ ẩm mục tiêu tương ứng và vận hành chu trình tưới an toàn, liên tục ngay cả khi mất kết nối mạng.

---

## Tính năng chính

### 1. Nhận diện giai đoạn sinh trưởng bằng AI
* Camera **OV3660** trên ESP32-CAM chụp ảnh cây cà chua định kỳ mỗi **2 giờ** (hoặc chụp tức thời theo yêu cầu từ Web).
* Mô hình học sâu (`tomato_best.keras`) phân loại cây vào 3 giai đoạn và tự động thiết lập ngưỡng độ ẩm đất mục tiêu:

| Giai đoạn | Nhãn AI | Ngưỡng độ ẩm mục tiêu |
| :--- | :--- | :---: |
| **Cây con** | `seedling` | **65%** |
| **Ra hoa** | `flowering` | **70%** |
| **Ra quả** | `fruiting` | **75%** |
| **Chưa xác định** *(độ tin cậy < 50%)* | `unknown` | **65%** |

### 2. Cơ chế tưới đa nhịp thông minh
Hệ thống vận hành theo máy trạng thái **Chờ (`IDLE`) → Bơm (`PUMPING`) → Nghỉ ngấm (`SOAKING`)** nhằm tránh tưới quá mức:
* **Chế độ tự động (chu kỳ 2 giờ):** Bơm **5 giây/nhịp**, nghỉ **5 giây** để nước ngấm rồi đo lại độ ẩm đất, tối đa **3 nhịp/phiên**.
* **Chế độ thủ công (từ Web Dashboard):** Bơm **15 giây/nhịp**, nghỉ **5 giây**, tối đa **3 nhịp**. Nếu đất đã gần hoặc đạt ngưỡng ẩm, máy bơm chạy **1 nhịp đơn 15 giây** rồi tự tắt.

### 3. Giám sát bể chứa 2 mét và bảo vệ máy bơm
* Cảm biến siêu âm chống nước **AJ-SR04M** đo mực nước cho bể cao **2 mét** (phạm vi hiệu dụng từ `20 cm` khi đầy đến `200 cm` khi cạn).
* Tự động chặn khởi động hoặc ngắt bơm khẩn cấp khi mực nước xuống dưới **15%**, kèm bộ lọc chống nhiễu tín hiệu trong quá trình động cơ vận hành.

### 4. Hoạt động độc lập khi mất mạng (Offline Mode)
* Tự động duy trì kết nối Wi-Fi và đồng bộ thời gian thực trực tiếp từ máy chủ (`UTC+7`, không phụ thuộc Internet ngoài).
* Khi mất Wi-Fi hoặc máy chủ tạm ngừng hoạt động, ESP32-CAM lưu tạm tối đa **12 bản ghi định kỳ** (ảnh JPEG, thông số cảm biến và dấu thời gian thực) vào **PSRAM**, đồng thời tiếp tục tự tưới theo giai đoạn cây đã ghi nhận trước đó.
* Khi có kết nối trở lại, toàn bộ dữ liệu đệm được tự động đồng bộ về cơ sở dữ liệu theo đúng thứ tự thời gian.

### 5. Giao diện Web Dashboard trực quan
* Hiển thị trực tiếp hình ảnh mới nhất từ camera, giai đoạn AI, độ ẩm đất, mực nước bể 2m và trạng thái máy bơm.
* Điều khiển bơm qua một nút bấm **Bật / Tắt** duy nhất tự động cập nhật trạng thái và thông báo khi chu kỳ tưới hoàn tất.
* Hỗ trợ tải ảnh mẫu (**Chọn ảnh thay thế**) để kiểm thử nhanh khả năng phân loại của mô hình AI trực tiếp trên bảng điều khiển.
* Bảng lịch sử hoạt động phân trang, tự động cập nhật theo thời gian thực.

---

## Kiến trúc hệ thống

```text
┌─────────────────────────┐      GPIO      ┌──────────────────────────┐
│   Cảm biến & Chấp hành  │◄──────────────►│     ESP32-CAM (Edge)     │
│ • Camera OV3660         │                │ • HTTP Server (Port 80)  │
│ • Cảm biến đất HW-080   │                │ • Máy trạng thái tưới    │
│ • Siêu âm AJ-SR04M (2m) │                │ • Lọc nhiễu siêu âm      │
│ • Relay 5V + 1N4007     │                │ • Hàng đợi Offline PSRAM │
│ • Máy bơm DC (nguồn rời)│                └────────────┬─────────────┘
└─────────────────────────┘                             │ Wi-Fi / HTTP
                                                        ▼
┌─────────────────────────┐   REST / JSON  ┌──────────────────────────┐
│      Web Dashboard      │◄──────────────►│   FastAPI Server (:3000) │
│ • Điều khiển tức thời   │                │ • Keras AI Classification│
│ • Giám sát 4 thông số   │                │ • SQLite (History DB)    │
│ • Lịch sử phân trang    │                │ • Lưu trữ ảnh /uploads   │
└─────────────────────────┘                └──────────────────────────┘
```

---

## Phần cứng & Sơ đồ đấu nối

| Linh kiện | Chân kết nối trên ESP32-CAM | Vai trò |
| :--- | :--- | :--- |
| **Cảm biến độ ẩm đất HW-080** | `DO` → **GPIO 13** | Đọc trạng thái đất khô (`HIGH`) / ẩm (`LOW`) |
| **Siêu âm chống nước AJ-SR04M** | `TRIG` → **GPIO 2**, `ECHO` → **GPIO 15** | Đo khoảng cách mặt nước bể cao 2m (`20–200 cm`) |
| **Module Relay 5V (Active LOW)** | `IN` → **Diode 1N4007 (DIP)** → **GPIO 14** | Đóng/ngắt máy bơm *(vạch bạc Diode quay về GPIO 14)* |
| **Camera TY-OV3660** | Cổng FPC mặc định (`PWDN` = **GPIO 32**) | Chụp ảnh cây cà chua gửi về mô hình AI |
| **Máy bơm nước DC** | Qua tiếp điểm `COM / NO` của Relay | Cấp nguồn rời độc lập để đảm bảo ổn định điện áp |

---

## Cấu trúc thư mục

```text
btl-iot-he-thong-cham-soc-ca-chua/
├── scrip_esp32-cam/
│   └── scrip_esp32-cam.ino      # Chương trình nhúng cho ESP32-CAM-MB
├── app/
│   ├── main.py                  # Máy chủ FastAPI, AI Keras & SQLite
│   ├── index.html               # Giao diện Web Dashboard
│   ├── tomato_best.keras        # Mô hình AI phân loại giai đoạn cà chua
│   ├── tomato_history.db        # Cơ sở dữ liệu lịch sử (tự khởi tạo)
│   ├── requirements.txt         # Các thư viện Python cần thiết
│   └── uploads/                 # Thư mục lưu trữ ảnh lịch sử
└── README.md
```

---

## Hướng dẫn cài đặt và vận hành

### 1. Khởi chạy máy chủ Backend (FastAPI + AI)

Yêu cầu môi trường: **Python 3.9+**

```bash
cd app
python -m venv .venv

# Kích hoạt môi trường ảo (Windows PowerShell)
.venv\Scripts\Activate.ps1

# Cài đặt các thư viện phụ thuộc
pip install -r requirements.txt

# Chạy máy chủ (mặc định tại cổng 3000)
python main.py
```

Mở trình duyệt và truy cập **`http://localhost:3000`** để sử dụng Web Dashboard.

### 2. Nạp chương trình cho ESP32-CAM

1. Mở tệp `scrip_esp32-cam/scrip_esp32-cam.ino` bằng **Arduino IDE**.
2. Cấu hình thông tin mạng Wi-Fi và địa chỉ IP máy chủ tại mục 1 của tệp:
   ```cpp
   const char* ssid       = "TEN_WIFI_CUA_BAN";
   const char* password   = "MAT_KHAU_WIFI";
   const char* serverHost = "192.168.137.1"; // Địa chỉ IP máy tính chạy FastAPI
   const int   serverPort = 3000;
   ```
3. Chọn board **AI Thinker ESP32-CAM**, chọn đúng cổng **COM** và bấm **Upload**.
4. Mở **Serial Monitor** ở tốc độ `115200 baud`, nhấn nút **RST** trên bo mạch để thiết bị kết nối Wi-Fi và đăng ký IP với máy chủ.

---

## Danh sách REST API

| Phương thức | Endpoint | Chức năng |
| :--- | :--- | :--- |
| `POST` | `/api/device/register` | ESP32 đăng ký IP nội bộ và đồng bộ thời gian từ máy chủ |
| `POST` | `/api/analyze` | Tiếp nhận ảnh, dữ liệu cảm biến định kỳ và dữ liệu đồng bộ Offline |
| `POST` | `/api/device/watering-done` | Ghi nhận kết quả hoàn tất chu kỳ tưới từ ESP32 |
| `POST` | `/api/device/alert` | Ghi nhận cảnh báo mực nước bể chạm ngưỡng cạn |
| `GET` | `/api/status` | Trả về trạng thái mới nhất của cảm biến, AI và máy bơm |
| `GET` | `/api/history?page=1&limit=10` | Truy vấn danh sách lịch sử hoạt động có phân trang |
| `POST` | `/api/control/check` | Yêu cầu ESP32 chụp ảnh và đọc cảm biến tức thời |
| `POST` | `/api/control/pump/{on\|off}` | Gửi lệnh bật hoặc tắt máy bơm từ Dashboard |
| `POST` | `/api/control/replace-image` | Tải ảnh kiểm thử AI và cập nhật giai đoạn cho hệ thống |

---

## Tác giả

* **Sinh viên thực hiện:** Bùi Trần Thanh Tùng — MSV: `B23DCCN896`
* **Lớp:** Nhóm 15 - INT14149 - 04
* **Học phần:** IoT và Ứng dụng
