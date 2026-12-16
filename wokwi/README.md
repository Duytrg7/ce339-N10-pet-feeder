# Bản xuất cho wokwi.com

Thư mục này là bản sao của firmware, sắp xếp đúng cấu trúc wokwi.com yêu cầu. **Không sửa code ở đây.** Sửa trong `firmware/src/`, rồi tạo lại thư mục này.

Khác với `firmware/src/`:
- `main.cpp` đổi tên thành `sketch.ino`.
- `sketch.ino` và `TimeService.cpp` có thêm `#define WOKWI_SIM` ở đầu file.
- `secrets.h` chỉ chứa giá trị mẫu. Dự án trên wokwi.com ai có link cũng xem được, nên **không điền mật khẩu thật**.
- `libraries.txt`: danh sách thư viện cho Library Manager của Wokwi.

Link dự án: _[điền link Wokwi]_
