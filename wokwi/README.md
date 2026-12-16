# Bản xuất cho wokwi.com

Thư mục này là bản sao của firmware, sắp xếp đúng cấu trúc wokwi.com yêu cầu. **Không sửa code ở đây.** Sửa trong `firmware/src/`, rồi tạo lại thư mục này.

Khác với `firmware/src/`:
- `main.cpp` đổi tên thành `sketch.ino`.
- `sketch.ino` và **mọi file `.cpp`** có thêm `#define WOKWI_SIM` ở đầu file. Bản web không có cờ build như PlatformIO, nên mỗi file phải tự bật cờ.
- `secrets.h` chỉ chứa giá trị mẫu. Dự án trên wokwi.com ai có link cũng xem được, nên **không điền mật khẩu thật**.
- `libraries.txt`: danh sách thư viện cho Library Manager của Wokwi.

Tạo lại thư mục này sau khi sửa firmware (Git Bash / Terminal, ở thư mục gốc repo): chép `firmware/src/*.h` và `*.cpp` sang đây, đổi `main.cpp` thành `sketch.ino`, thêm `#define WOKWI_SIM` vào đầu `sketch.ino` và mọi `.cpp`.

**Các file cần có trên wokwi.com (21 file):** `sketch.ino`, `diagram.json`, `libraries.txt`, `secrets.h`, và cặp `.h/.cpp` của `MqttService`, `ScaleTask`, `WeightSensor`, `Feeder`, `FeedSchedule`, `TimeService`, `BuzzerService`, `FoodAlertService`, `AnomalyDetector`.

**Lệnh Serial khi chạy mô phỏng:** `stock <g>` (nạp hộp ảo), `eat <0–100>` (% khẩu phần thú ăn), `clean` (dọn khay), `sim` (xem trạng thái giả lập), `net_off` / `net_on` (giả lập mất mạng), `queue`, `ai_reset`.

Link dự án: _[điền link Wokwi]_
