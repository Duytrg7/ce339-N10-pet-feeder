# Nhật ký sử dụng AI – CE339 Nhóm N07

Ghi nhận quá trình sử dụng công cụ AI theo quy định **vùng XANH** của môn học.

## SV4 – Đặng Quang Huy (MSSV: 23520598)

### 1. Thiết kế module Sliding Z-score trên ESP32 (`AnomalyDetector`)
- **Công cụ:** Gemini
- **Mục đích:** Xây dựng lớp C++ `AnomalyDetector` chạy không cấp phát động trên ESP32, tính điểm Z-score trên cửa sổ trượt 14 bữa, hỗ trợ xuất chuỗi JSON đúng chuẩn topic `ce339/N07/feeder/01/event`.
- **Cách kiểm chứng & chỉnh sửa:**
  - Đối chiếu công thức $\mu$, $\sigma$, chặn sàn `minStdDev = 2.0 g` và cơ chế không đưa mẫu bất thường vào baseline để tránh trượt nền khi thú bỏ ăn liên tiếp.
  - Biên dịch bằng `g++ -std=c++17 -Wall -Wextra` (0 lỗi, 0 cảnh báo) và chạy unit test kiểm tra các ca warm-up, bữa bình thường, bỏ ăn đơn lẻ, bỏ ăn 3 bữa liên tiếp.

### 2. Thiết kế module cảnh báo hết thức ăn có Hysteresis (`FoodAlertService`)
- **Công cụ:** Gemini
- **Mục đích:** Xây dựng máy trạng thái 2 ngưỡng (`200 g` / `230 g`) kèm chống dội `3` mẫu liên tiếp để không báo lặp `low_food` khi load cell nhiễu quanh ngưỡng.
- **Cách kiểm chứng & chỉnh sửa:**
  - Chạy unit test C++ kiểm tra chuyển trạng thái `NORMAL -> LOW_FOOD -> NORMAL` và xác nhận không bắn lại sự kiện khi giá trị dao động trong dải trễ.
  - Chạy mô phỏng đối chứng `ai/hysteresis_test.py` trên 110 mẫu nhiễu: ngưỡng đơn báo lặp 10 lần, hysteresis báo đúng 2 lần.

### 3. Xây dựng bộ kịch bản kiểm thử và công cụ đo chỉ tiêu (`ai/*.py`)
- **Công cụ:** Gemini
- **Mục đích:** Viết `zscore_simulator.py`, `hysteresis_test.py`, `mqtt_logger.py` (ghi CSV qua `paho-mqtt`) và `evaluate_metrics.py` (tự tính 5 chỉ tiêu từ CSV).
- **Cách kiểm chứng & chỉnh sửa:**
  - Thực thi trực tiếp `zscore_simulator.py`, `hysteresis_test.py`, `evaluate_metrics.py` để xác nhận sinh đủ file CSV (`meal_scenarios.csv`, `hysteresis_sim.csv`) và tính đúng `TPR = 100.0%`, `FPR = 0.0%`.
  - Kiểm tra cú pháp `mqtt_logger.py` bằng `py_compile` và đối chiếu đúng tiền tố topic `ce339/N07/feeder/01/`.
