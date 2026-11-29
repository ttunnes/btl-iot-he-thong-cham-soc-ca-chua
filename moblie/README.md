# Vườn cà chua trên Android

Ứng dụng hiển thị ảnh ESP32-CAM, kết quả nhận diện, độ ẩm đất, mức nước, trạng thái bơm và lịch sử từ máy chủ FastAPI của dự án. Bạn có thể kiểm tra cảm biến, bật/tắt bơm và chọn ảnh trên điện thoại để chạy nhận diện. Máy tính chạy mô hình AI như khi dùng bản web.

## Chạy lần đầu trên điện thoại thật

Nếu đã có `VuonCaChua.apk` ở thư mục gốc, chép APK sang điện thoại rồi mở để cài hoặc cập nhật bản 1.0. Bạn có thể bỏ qua bước 3 và 4. Màn hình **Tổng quan** hiển thị ảnh, kết quả AI, cảm biến và nút điều khiển bơm. Chọn **Lịch sử** ở cuối màn hình để xem các lần đo và tưới.

1. Trên máy tính, mở PowerShell ở thư mục gốc dự án. Nếu đang chạy phiên bản máy chủ cũ, dừng nó bằng Ctrl+C. Chạy máy chủ đã cập nhật bằng hai lệnh sau.

   ```powershell
   cd app
   .\.venv\Scripts\python.exe server.py
   ```

   Nếu dùng gói mã nguồn tải về, chép các tệp trong thư mục `app` của gói vào thư mục `app` hiện có của dự án trước khi chạy. Mô hình AI, môi trường Python và dữ liệu vườn dùng lại từ dự án.

2. Kết nối điện thoại với cùng Wi-Fi hoặc điểm phát sóng mà ESP32 dùng. Mở `http://192.168.137.1:3000` trong Chrome trên điện thoại. Khi thấy ảnh và bảng điều khiển, điện thoại đã truy cập được máy chủ. Nếu dùng Wi-Fi gia đình, lấy địa chỉ IPv4 Wi-Fi của máy tính bằng `ipconfig` và dùng địa chỉ đó với cổng 3000. Nếu Windows hỏi quyền cho máy chủ, cho phép trên mạng riêng mà bạn đang dùng.
3. Cài Android Studio với JDK 17 trở lên, Android SDK Platform 35 và Android SDK Build-Tools 35. Trên Windows, mở PowerShell tại thư mục `moblie` và chạy `.\gradlew.bat :app:assembleDebug`. Lần đầu cần Internet để lấy Gradle và các gói Android. Nếu Gradle báo thiếu vị trí SDK, mở thư mục `moblie` bằng Android Studio để IDE nhận SDK, hoặc đặt `ANDROID_HOME` trỏ tới thư mục SDK.
4. Chép `app\build\outputs\apk\debug\app-debug.apk` trong `moblie` sang điện thoại Android 8 trở lên rồi mở để cài. Cũng có thể mở `moblie` trong Android Studio, chọn điện thoại đã bật USB debugging và nhấn **Run**.
5. Mở **Vườn cà chua**. Nếu cần đổi địa chỉ, nhấn **Cài đặt**, nhập địa chỉ máy chủ rồi nhấn **Lưu**. Để bật tính năng bổ sung, đánh dấu **Nhận cảnh báo cạn nước và báo cáo ESP32 khi đóng ứng dụng**, nhấn **Lưu** và cấp quyền khi Android hỏi. Bạn có thể bỏ chọn mục này bất cứ lúc nào.

## Điện thoại sẽ báo khi nào?

- **Cần cấp nước** khi máy chủ nhận phép đo hợp lệ từ ESP32 báo bể cạn hoặc mức nước từ 15% trở xuống. Mỗi đợt cạn chỉ báo một lần. Sau khi đo được mức nước trên ngưỡng, ứng dụng có thể cảnh báo ở lần cạn tiếp theo. Mức `-1` cho biết cảm biến chưa đo được.
- **Báo cáo định kỳ** khi ESP32 gửi ảnh và kết quả đo theo chu kỳ hiện tại, khoảng 2 giờ. Thông báo ghi thời điểm đo, độ ẩm đất và mức nước. Báo cáo ESP32 lưu khi mất mạng được đánh dấu là báo cáo đồng bộ. Thao tác kiểm tra hoặc thay ảnh thủ công không tạo thông báo báo cáo định kỳ.
- **Lần đầu kết nối**, điện thoại bắt đầu từ báo cáo mới, đồng thời hiển thị cảnh báo cạn đang có hiệu lực trong dữ liệu theo dõi. Ở những lần sau, nếu mất Wi-Fi, điện thoại đọc bù các báo cáo khi kết nối lại. Nếu máy chủ đã ghi nhận bể được châm, điện thoại sẽ bỏ qua yêu cầu châm nước cũ.
- Điện thoại kiểm tra sự kiện khoảng 10 giây một lần khi kết nối tốt. Cảnh báo phụ thuộc vào thời điểm ESP32 đo và gửi dữ liệu. Khi bơm nghỉ, bể có thể đã cạn trước lần đo tiếp theo. Chế độ tiết kiệm pin của điện thoại có thể làm thông báo đến muộn.
- Máy chủ trên laptop phải chạy và điện thoại phải truy cập được máy chủ. Với địa chỉ Wi-Fi nội bộ, điện thoại ra ngoài dùng 4G sẽ nhận bù sau khi về mạng của vườn. Sau khi bấm **Buộc dừng** hoặc khởi động lại điện thoại, hãy mở ứng dụng một lần để tiếp tục. Bạn có thể ngừng theo dõi bằng cách bỏ chọn ô thông báo trong **Cài đặt** rồi nhấn **Lưu**.

## Kiểm tra thông báo cạn trên bộ thật

1. Bật theo dõi và chờ điện thoại kết nối. Để bơm tắt.
2. Khi cảm biến đang đo được mực nước thấp hợp lệ, đưa ứng dụng Android về màn hình chính. Trên web ở laptop, bấm **Kiểm tra ảnh & cảm biến ngay** để ESP32 gửi số đo mới. Điện thoại sẽ hiện yêu cầu cấp nước nếu đây là một đợt cạn mới.
3. Châm nước và kiểm tra lại trên web để ghi nhận mức nước đã phục hồi. Để thử thông báo báo cáo, giữ máy chủ chạy đến chu kỳ gửi kế tiếp của ESP32.

Bộ kiểm thử cho luồng thông báo dùng máy chủ và cơ sở dữ liệu tạm. Tại thư mục gốc chạy `.\app\.venv\Scripts\python.exe -m unittest discover -s moblie/tests -v`.
