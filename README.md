# Máy Cho Thú Cưng Ăn Tự Động – CE339 Nhóm N10

> Bài tập lớn môn **CE339 – Công nghệ IoT và ứng dụng**, HK1 2026–2027, Trường ĐH Công nghệ Thông tin – ĐHQG TP.HCM.
> GV hướng dẫn: ThS. Nguyễn Duy Xuân Bách.
> Đề tài **tự đề xuất**, dự kiến hoàn thành tới **cấp Mở rộng**.

Hệ thống trên **ESP32** cho thú cưng ăn theo lịch, xả đúng số gram nhờ 2 load cell, gửi dữ liệu qua **MQTT** lên dashboard, cho phép điều khiển từ xa và **phát hiện thú cưng bỏ ăn bất thường bằng z-score chạy ngay trên ESP32**. Toàn bộ hệ thống chạy được trên **Wokwi**.

---

## Nguồn gốc

Dự án phát triển tiếp từ đồ án cá nhân [Smart Pet Feeding System](https://github.com/Duytrg7/Smart-Pet-Feeding-System) (ESP32 + Firebase). Các module tái sử dụng: `Feeder`, `WeightSensor`, `FeedSchedule`, `BuzzerService`, `TimeService`, giao diện web.

Phần làm mới trong môn CE339:

- Thay Firebase bằng MQTT (telemetry, cmd/ack, LWT, retained, config).
- Tách firmware thành các task FreeRTOS.
- Chạy hệ thống trên Wokwi, có chế độ giả lập khối lượng.
- Thêm thành phần AI (z-score).
- Lưu lịch sử bữa ăn và đo đạc theo chỉ tiêu.

---

## Thành viên

| Vai | Họ và tên | MSSV | Phụ trách |
|---|---|---|---|
| SV1 – Firmware | Trịnh Minh Duy | 23520393 | Đọc 2 load cell + lọc trung vị/EMA, servo xả theo gram, task FreeRTOS, giả lập Wokwi, chống dội nút |
| SV2 – MQTT | Trương Sĩ Duy | 23520396 | Cây topic, telemetry JSON, cmd/ack, LWT + retained, config qua topic + NVS, gửi bù khi mất Wi-Fi |
| SV3 – Dashboard + Backend | Nguyễn Đào Duy | 23520373 | Dashboard MQTT qua WebSocket / Node-RED, lưu lịch sử SQLite (backend TH4), xuất CSV |
| SV4 – AI + Đo đạc | Đặng Quang Huy | 23520598 | z-score phát hiện bỏ ăn, cảnh báo hết thức ăn có hysteresis, kịch bản kiểm thử, đo chỉ tiêu, báo cáo |

---

## Sơ đồ khối

> Thiết kế chi tiết (bảng nối dây, payload từng topic, luồng giám sát / điều khiển, bảng chỉ tiêu): [`docs/design.md`](docs/design.md)

```mermaid
flowchart LR
    subgraph ESP32["ESP32 (FreeRTOS)"]
        T1["Task cân<br/>HX711 ×2 + lọc"]
        T2["Task điều khiển<br/>lịch NTP, servo, nút"]
        T3["Task MQTT"]
        AI["z-score<br/>bỏ ăn bất thường"]
    end

    LC1["Load cell hộp chứa"] --> T1
    LC2["Load cell khay"] --> T1
    BTN["Nút nhấn"] --> T2
    T2 --> SERVO["Servo cửa xả"]
    T2 --> BUZ["Buzzer / LED"]
    T1 --> AI
    T3 <-->|"MQTT"| BROKER[("Broker công cộng")]
    BROKER <-->|"WebSocket"| DASH["Dashboard"]
    BROKER --> BE["Backend TH4<br/>SQLite"]
```

**Luồng giám sát:** cảm biến → lọc → ESP32 → `telemetry` / `event` → broker → dashboard + backend.
**Luồng điều khiển:** dashboard → `cmd` / `config` → broker → ESP32 → servo, rồi ESP32 trả `ack` để đo độ trễ.

---

## Linh kiện (Wokwi)

| Linh kiện | Part Wokwi | Vai trò |
|---|---|---|
| ESP32 DevKit | `board-esp32-devkit-c-v4` | Bộ điều khiển trung tâm |
| 2× HX711 + load cell | `wokwi-hx711` | Cân hộp chứa và khay ăn |
| Servo | `wokwi-servo` | Cửa xả thức ăn |
| Nút nhấn | `wokwi-pushbutton` | Cho ăn tại chỗ |
| Buzzer | `wokwi-buzzer` | Báo giờ ăn / cảnh báo |
| LED + điện trở 220 Ω | `wokwi-led`, `wokwi-resistor` | Sáng khi đã kết nối MQTT |

Sơ đồ nối dây: [`firmware/diagram.json`](firmware/diagram.json).

> Trên Wokwi, khối lượng load cell được chỉnh bằng thanh trượt và không tự giảm khi servo mở. Chế độ giả lập khối lượng (hộp chứa giảm, khay tăng khi xả) sẽ thêm ở Mốc 2. Bản phần cứng thật dùng thêm RTC DS1302 (Wokwi không có linh kiện này).

---

## Cây topic MQTT

Tiền tố bắt buộc: `ce339/N10/`

| Topic | Hướng | Retained | Nội dung |
|---|---|---|---|
| `ce339/N10/feeder/01/telemetry` | ESP → | – | `{"ts":..., "hopper_g":..., "tray_g":..., "food":..., "feeding":...}` mỗi 10 s |
| `ce339/N10/feeder/01/state` | ESP → | ✔ | Trạng thái: đang xả, lịch hiện tại, gram/bữa |
| `ce339/N10/feeder/01/status` | ESP → | ✔ | `online` / `offline` (LWT) |
| `ce339/N10/feeder/01/event` | ESP → | – | Nhật ký: `dispensed`, `meal_consumed`, `food_state` |
| `ce339/N10/feeder/01/ack` | ESP → | – | Phản hồi lệnh kèm `id` để đo độ trễ |
| `ce339/N10/feeder/01/cmd` | → ESP | – | `{"id":17, "action":"feed", "grams":20}` |
| `ce339/N10/feeder/01/config` | → ESP | ✔ | Lịch cho ăn, gram/bữa, ngưỡng cảnh báo (lưu NVS) |

---

## Phạm vi thực hiện

### Bắt buộc
- [x] Đọc 2 load cell bằng task FreeRTOS (`ScaleTask`, core 0), lọc trung vị 5 mẫu + EMA
- [x] Gửi telemetry MQTT (JSON) mỗi 10 s
- [x] Dashboard: biểu đồ khối lượng, nút cho ăn X gram, chỉnh lịch
- [x] Cho ăn theo lịch NTP, xả theo gram có vòng kín bằng cân
- [x] Cảnh báo sắp hết thức ăn có hysteresis *(`FoodAlertService`, đã ghép vào `main.cpp`: event `low_food`, ngưỡng đổi qua `config`)*
- [x] **AI:** z-score trượt trên lượng ăn mỗi bữa, chạy trên ESP32, phát hiện bỏ ăn bất thường *(`AnomalyDetector`, đã ghép vào `main.cpp`: event `anomaly` sau mỗi `meal_consumed`, lịch sử lưu NVS)*

### Mở rộng
- [x] Online/offline bằng LWT + retained
- [x] Nhận cấu hình qua topic `config`, lưu NVS, khôi phục sau `ESP.restart()`
- [x] Lưu lịch sử bữa ăn vào SQLite qua backend TH4
- [x] Mất Wi-Fi thì lưu tạm, có mạng thì gửi bù
- [x] Chống dội nút nhấn

---

## Chỉ tiêu đo

| Chỉ tiêu | Mục tiêu | Cách đo | Kết quả |
|---|---|---|---|
| Chu kỳ gửi telemetry | Sai lệch ≤ 5% | Timestamp các bản tin tại backend / `ai/mqtt_logger.py` | _chờ tích hợp Wokwi/ESP32 (đã sẵn script đo & tính tự động)_ |
| Độ trễ lệnh dashboard → servo | ≤ 2 s | 20 lần, đối chiếu `cmd` và `ack` bằng `ai/mqtt_logger.py` | _chờ tích hợp Wokwi/ESP32 (đã sẵn script bắn 20 lệnh tự động)_ |
| Sai số xả theo gram | ≤ ±10% | 20 lần, so mục tiêu với lượng xả thực trong `data/dispense_accuracy.csv` | _chờ tích hợp Wokwi/ESP32 (đã sẵn script tổng hợp sai số)_ |
| Cảnh báo hết thức ăn | Không báo lặp quanh ngưỡng | Cho khối lượng dao động nhiễu quanh ngưỡng 200 g (`ai/hysteresis_test.py`) | **ĐẠT (mô phỏng):** Ngưỡng đơn báo lặp 10 lần vs Hysteresis + Debounce chỉ báo đúng 2 lần / 2 đợt cạn (0 lần báo lặp) |
| z-score bỏ ăn | Báo cáo tỉ lệ phát hiện / báo giả | Bộ kịch bản 62 bữa ăn bình thường + bất thường (`ai/zscore_simulator.py`) | **ĐẠT (mô phỏng):** Phát hiện `TPR = 100.0%` (9/9), Báo giả `FPR = 0.0%` (0/47), `Precision = 100.0%`, `F1 = 100.0%` |

Số liệu thô khi đo tích hợp hệ thống lưu trong `data/`; số liệu kiểm thử thuật toán độc lập lưu trong `ai/`.

---

---

## Chi tiết thành phần AI, Cảnh báo & Kiểm thử (SV4 – Đặng Quang Huy)

### 1. Thuật toán AI – Sliding Z-score phát hiện bỏ ăn bất thường (`AnomalyDetector`)

- **Mã nguồn ESP32:** `firmware/src/AnomalyDetector.h`, `firmware/src/AnomalyDetector.cpp`
- **Bản mô phỏng & kiểm thử Python (khớp 100% logic C++):** `ai/zscore_simulator.py`, `ai/meal_scenarios.csv`

#### Nguyên lý toán học
Thay vì đặt ngưỡng gram cố định (không thích nghi được với từng giống thú cưng hoặc thay đổi khẩu phần), hệ thống duy trì một **cửa sổ trượt (sliding window)** kích thước $W$ lưu lượng thức ăn tiêu thụ thực tế của $W$ bữa ăn bình thường gần nhất. Khi kết thúc một bữa ăn với lượng tiêu thụ $x_t$ (gram), ESP32 tính trung bình $\mu$ và độ lệch chuẩn $\sigma$ của cửa sổ trước đó rồi xác định điểm chuẩn hóa Z-score:

$$
z_t = \frac{x_t - \mu}{\max(\sigma,\ \sigma_{\min})}
$$

- **Điều kiện kích hoạt bất thường (`anomaly`):** chỉ xét đuôi trái $z_t \le -z_{\text{thresh}}$ (thú ăn ít bất thường hoặc bỏ ăn hoàn toàn), không báo động nhầm khi thú ăn nhỉnh hơn bình thường.
- **Chặn dưới độ lệch chuẩn ($\sigma_{\min}$):** tránh lỗi chia cho 0 hoặc báo giả quá nhạy khi nhiều bữa liên tiếp có khối lượng gần như giống hệt nhau.
- **Cơ chế chống ô nhiễm nền (Baseline Anti-Pollution):** chỉ những bữa ăn được kết luận bình thường mới được đẩy vào cửa sổ trượt. Nếu thú cưng bị bệnh và bỏ ăn 2–3 bữa liên tiếp, giá trị trung bình $\mu$ không bị kéo tụt xuống, đảm bảo các bữa bỏ ăn sau vẫn tiếp tục bị phát hiện.
- **Tối ưu cho vi điều khiển ESP32:** sử dụng mảng tĩnh cố định (`MAX_WINDOW_SIZE = 30`, tốn khoảng 120 byte RAM cho buffer `float`), không cấp phát động (`malloc`/`new`), không phụ thuộc thư viện ngoài, độ phức tạp tính toán $O(W)$ chạy trong vài chục micro giây.

#### Tham số mặc định

| Tham số | Giá trị mặc định | Ý nghĩa |
|---|---|---|
| `windowSize` ($W$) | `14` | Cửa sổ trượt 14 bữa gần nhất (tương đương 7 ngày × 2 bữa/ngày) |
| `minSamples` | `5` | Giai đoạn làm nóng (warm-up): thu tối thiểu 5 bữa đầu để lập nền trước khi bật phát hiện |
| `zThreshold` ($z_{\text{thresh}}$) | `2.0` | Ngưỡng kích hoạt bất thường khi $z \le -2.0$ |
| `minStdDev` ($\sigma_{\min}$) | `2.0 g` | Sàn độ lệch chuẩn tối thiểu |

#### Định dạng JSON xuất lên MQTT (`ce339/N10/feeder/01/event`)
Module tự động định dạng JSON bằng `AnomalyDetector::formatEventJson(...)` với trường `type` là `"anomaly"` (nếu bất thường) hoặc `"meal_consumed"` (nếu bình thường):

```json
{"ts":1733220000,"type":"anomaly","eaten_g":0.00,"mean_g":39.88,"std_g":0.77,"z":-19.94,"samples":6}
```

#### Kịch bản và kết quả kiểm thử (`ai/zscore_simulator.py`)
Bộ kịch bản gồm **62 bữa ăn** (6 bữa warm-up không tính điểm + **56 bữa đánh giá**: 47 bữa bình thường và 9 bữa bất thường) xoay quanh khẩu phần chuẩn ~40 g:

| Nhóm kịch bản | Số bữa | Đặc tả dữ liệu | Nhãn thật | Kết quả phát hiện |
|---|---:|---|---|---|
| `warmup_normal` | 6 | 38.8–41.1 g (khởi tạo nền) | Warm-up | Chưa kích hoạt (đúng thiết kế) |
| `normal_stable` / `recovery` / `between` | 41 | Phân phối chuẩn quanh 40 g ($\sigma \approx 1.5\text{ g}$) | Bình thường (0) | 41/41 đúng (0 báo giả) |
| `normal_mild_dip` | 6 | Giảm nhẹ tự nhiên 37.0–39.0 g | Bình thường (0) | 6/6 đúng (0 báo giả) |
| `skip_full_single` | 1 | Bỏ ăn hoàn toàn (0.0 g) | Bất thường (1) | 1/1 phát hiện |
| `skip_partial` | 2 | Ăn ít hơn một nửa (18.5 g, 22.0 g) | Bất thường (1) | 2/2 phát hiện |
| `skip_consecutive_3` | 3 | Bỏ ăn 3 bữa liên tiếp (2.0 g, 0.5 g, 10.0 g) | Bất thường (1) | 3/3 phát hiện (nền không bị lệch) |
| `skip_intermittent` | 3 | Ăn rất ít xen kẽ (15.0 g, 5.0 g, 24.0 g) | Bất thường (1) | 3/3 phát hiện |

- **Ma trận nhầm lẫn:** `TP = 9`, `FP = 0`, `TN = 47`, `FN = 0`
- **Chỉ số đánh giá:** Tỉ lệ phát hiện `TPR = 100.0%`, Tỉ lệ báo giả `FPR = 0.0%`, `Precision = 100.0%`, `F1-score = 100.0%`.

---

### 2. Cảnh báo hết thức ăn có Hysteresis & Debounce (`FoodAlertService`)

- **Mã nguồn ESP32:** `firmware/src/FoodAlertService.h`, `firmware/src/FoodAlertService.cpp`
- **Bản kiểm thử Python:** `ai/hysteresis_test.py`, `ai/hysteresis_sim.csv`

#### Máy trạng thái chống báo lặp
Cảm biến tải (HX711) luôn tồn tại nhiễu dao động vài gram. Nếu dùng ngưỡng đơn (ví dụ `hopper_g <= 200`), mỗi lần giá trị nhảy qua lại `199 g ↔ 201 g`, thiết bị sẽ bắn cảnh báo `low_food` liên tục. `FoodAlertService` giải quyết triệt để bằng **dải trễ (Hysteresis)** kết hợp **bộ đếm chống dội (Debounce)**:

```mermaid
stateDiagram-v2
    [*] --> NORMAL
    NORMAL --> LOW_FOOD : hopper_g <= 200g (3 mẫu liên tiếp) / Gửi sự kiện low_food 1 lần
    LOW_FOOD --> NORMAL : hopper_g >= 230g (3 mẫu liên tiếp) / Khôi phục sau khi nạp thêm
```

- **Ngưỡng dưới (`lowThresholdG`):** `200.0 g` — mức kích hoạt trạng thái sắp hết thức ăn.
- **Độ rộng trễ (`hysteresisG`):** `30.0 g` → **Ngưỡng khôi phục:** `230.0 g`.
- **Số mẫu xác nhận (`debounceSamples`):** `3` mẫu đọc liên tiếp thỏa ngưỡng mới chuyển trạng thái, loại bỏ nhiễu gai tức thời.
- Hỗ trợ cập nhật ngưỡng động từ topic `ce339/N10/feeder/01/config` thông qua hàm `setThresholds(...)`.

#### Định dạng JSON xuất lên MQTT (`ce339/N10/feeder/01/event`)
```json
{"ts":1733220010,"type":"low_food","hopper_g":197.00,"low_thresh_g":200.00,"high_thresh_g":230.00}
```

#### Kết quả so sánh mô phỏng (`ai/hysteresis_test.py`)
Thử nghiệm trên chuỗi **110 mẫu** gồm 2 đợt cạn thức ăn kèm dao động nhiễu hình sin $\pm 4.5\text{ g}$ và nhiễu ngẫu nhiên $\pm 2.0\text{ g}$ quanh ngưỡng 200 g, xen giữa là 1 đợt nạp thêm lên 350 g:

| Phương pháp | Số đợt cạn thực tế | Số lần bắn cảnh báo `low_food` | Kết luận |
|---|---:|---:|---|
| Ngưỡng đơn (`hopper_g <= 200 g`) | 2 | **10 lần** (báo lặp 8 lần do nhiễu) | Không đạt |
| **Hysteresis (200 g / 230 g) + Debounce (3 mẫu)** | 2 | **2 lần** (đúng 1 lần/đợt, 0 lần lặp) | **ĐẠT** |

---

### 3. Giao diện tích hợp Firmware (dành cho SV1 & SV2 ghép vào `main.cpp`)

Hai module C++ độc lập hoàn toàn (đã biên dịch kiểm tra sạch cảnh báo bằng `g++ -std=c++17 -Wall -Wextra` và vượt qua unit test):

```cpp
#include "AnomalyDetector.h"
#include "FoodAlertService.h"

AnomalyDetector anomalyDetector(14, 5, 2.0f, 2.0f);
FoodAlertService foodAlert(200.0f, 30.0f, 3);

// 1) Trong Task cân (sau khi đã lọc khối lượng hộp chứa hopperGrams):
if (foodAlert.update(hopperGrams) == FoodAlertTransition::ENTER_LOW_FOOD) {
    char payload[160];
    foodAlert.formatLowFoodEventJson(hopperGrams, nowEpochSec, payload, sizeof(payload));
    mqtt.publish("ce339/N10/feeder/01/event", payload);
}

// 2) Sau khi kết thúc một bữa ăn (eatenGrams = lượng thức ăn đã giảm trên khay):
AnomalyResult res = anomalyDetector.evaluate(eatenGrams);
char payload[180];
AnomalyDetector::formatEventJson(res, nowEpochSec, payload, sizeof(payload));
mqtt.publish("ce339/N10/feeder/01/event", payload);
```

---

### 4. Quy trình & công cụ đo đạc 5 chỉ tiêu (`ai/mqtt_logger.py`, `ai/evaluate_metrics.py`)

Bộ script tự động hóa toàn bộ khâu thu thập dữ liệu MQTT thực tế và xuất bảng tổng hợp:

| File script | Vai trò | File CSV đầu ra |
|---|---|---|
| `ai/zscore_simulator.py` | Chạy bộ kịch bản 62 bữa ăn, tính TP/FP/TN/FN, TPR, FPR, F1 | `ai/meal_scenarios.csv` |
| `ai/hysteresis_test.py` | So sánh ngưỡng đơn vs Hysteresis + Debounce trên 110 mẫu nhiễu | `ai/hysteresis_sim.csv` |
| `ai/mqtt_logger.py` | Subscribe `ce339/N10/feeder/01/#`, ghi timestamp thực nhận telemetry/event, tự động bắn 20 lệnh `cmd` đo độ trễ `cmd → ack` và ghi sai số xả `feed` | `data/telemetry_log.csv`, `data/latency_log.csv`, `data/dispense_accuracy.csv`, `data/event_log.csv` |
| `ai/evaluate_metrics.py` | Đọc các file CSV trên, kiểm tra tiêu chí ĐẠT/CHƯA ĐẠT và in bảng Markdown | In trực tiếp ra terminal |

#### Lệnh chạy kiểm thử và thu thập số liệu (chạy từ thư mục gốc dự án)

```bash
# 1. Cài thư viện MQTT (chỉ cần chạy 1 lần khi chuẩn bị đo qua broker)
pip install paho-mqtt

# 2. Chạy lại kiểm thử mô phỏng AI & Hysteresis
python ai/zscore_simulator.py
python ai/hysteresis_test.py

# 3. Nghe log telemetry & event thực tế từ Wokwi / ESP32 trong 180 giây
python ai/mqtt_logger.py --broker broker.hivemq.com --mode listen --duration 180

# 4. Tự động gửi 20 lệnh feed (20 g/lần) để đo độ trễ cmd -> ack và sai số xả
python ai/mqtt_logger.py --broker broker.hivemq.com --mode benchmark --runs 20 --grams 20

# 5. Tổng hợp toàn bộ 5 chỉ tiêu thành bảng Markdown để cập nhật README
python ai/evaluate_metrics.py --data-dir data --ai-dir ai
```

---

## Phân tích tích hợp, Tài nguyên & Rủi ro đo đạc (SV4)

### 1. Luồng tương tác đo đạc đầu–cuối (`cmd → ack` & `event`)

Sơ đồ dưới đây mô tả trình tự trao đổi bản tin giữa công cụ đo tự động `ai/mqtt_logger.py` của SV4, broker công cộng `broker.hivemq.com:1883` và ESP32 khi thực hiện kiểm thử Mốc 2:

```mermaid
sequenceDiagram
    autonumber
    participant TEST as ai/mqtt_logger.py (SV4)
    participant MQTT as Broker (broker.hivemq.com)
    participant ESP as ESP32 (Feeder + SV4 Modules)

    Note over TEST,ESP: Kịch bản A — Đo độ trễ lệnh (20 lần) & Sai số xả
    TEST->>MQTT: Publish ce339/N10/feeder/01/cmd<br/>{"id":1, "action":"feed", "grams":20}
    MQTT->>ESP: Forward cmd
    ESP-->>MQTT: Publish ce339/N10/feeder/01/ack {"id":1, ...}
    MQTT-->>TEST: Nhận ack → Ghi latency_s vào data/latency_log.csv
    ESP->>ESP: Feeder xả nhịp (pulse) + chờ settle
    ESP-->>MQTT: Publish event {"type":"feed", "target_g":20, "actual_g":...}
    MQTT-->>TEST: Tính error_pct → Lưu data/dispense_accuracy.csv

    Note over TEST,ESP: Kịch bản B — Cảnh báo hết thức ăn & Z-score bỏ ăn
    ESP->>ESP: Đọc hopper_g mỗi 3s → FoodAlertService.update()
    ESP-->>MQTT: Publish event {"type":"low_food", ...} (chỉ 1 lần)
    ESP->>ESP: Đợi MEAL_MEASURE_DELAY → Tính consumed → AnomalyDetector.evaluate()
    ESP-->>MQTT: Publish event {"type":"anomaly" | "meal_consumed", "z":...}
    MQTT-->>TEST: Lưu toàn bộ vào data/event_log.csv
```

---

### 2. Trực quan hóa kết quả kiểm thử độc lập

#### Cơ cấu bộ kịch bản 62 bữa ăn kiểm thử Z-score (`ai/zscore_simulator.py`)

```mermaid
pie showData
    title Phân bố 62 bữa ăn trong bộ kiểm thử Sliding Z-score
    "Bữa bình thường (TN = 47, Báo giả = 0)" : 47
    "Bữa bỏ ăn / ăn ít bất thường (TP = 9, Bỏ sót = 0)" : 9
    "Giai đoạn Warm-up khởi tạo nền (không chấm điểm)" : 6
```

#### Đối chứng số lần phát cảnh báo `low_food` khi nhiễu quanh ngưỡng 200 g (`ai/hysteresis_test.py`)

```mermaid
xychart-beta
    title "Số lần cảnh báo low_food (110 mẫu nhiễu)"
    x-axis ["Kỳ vọng (2 đợt)", "Ngưỡng đơn 200g", "Hysteresis (SV4)"]
    y-axis "Số lần gửi MQTT" 0 --> 12
    bar [2, 10, 2]
```
---

### 3. Đánh giá chi phí tài nguyên trên ESP32

Hai module của SV4 được thiết kế hướng nhúng, **không cấp phát bộ nhớ động** (`malloc`/`new`) nhằm tránh phân mảnh Heap khi ESP32 chạy FreeRTOS dài ngày:

| Thành phần | Bộ nhớ RAM tĩnh (ước tính) | Cấp phát động (Heap) | Độ phức tạp tính toán | Kích thước gói JSON MQTT | Chu kỳ gọi đề xuất |
|---|---:|---:|---|---|---|
| `AnomalyDetector` | ~140 bytes (`float[30]` + biến trạng thái) | `0 bytes` | $O(W)$ với $W = 14$ (~vài chục $\mu\text{s}$) | ~100–120 bytes / sự kiện | 1 lần / bữa ăn (sau `MEAL_MEASURE_DELAY`) |
| `FoodAlertService` | ~16 bytes (ngưỡng + bộ đếm debounce) | `0 bytes` | $O(1)$ | ~95–110 bytes / sự kiện | Mỗi `3 s` theo `WEIGHT_INTERVAL` (xác nhận sau `9 s`) |

---

### 4. Ma trận rủi ro đo đạc & Lưu ý rà soát từ mã nguồn gốc

Qua rà soát mã nguồn nền trong `firmware/src/` (`main.cpp`, `Feeder.h`, `Feeder.cpp`, `secrets.example.h`), SV4 ghi nhận sẵn các yếu tố có thể ảnh hưởng trực tiếp tới số liệu đo ở Mốc 2 để nhóm chủ động xử lý:

| Hạng mục rà soát | Phát hiện thực tế trong mã nguồn | Ảnh hưởng đến chỉ tiêu đo | Phương án kiểm soát / Giải thích báo cáo |
|---|---|---|---|
| **Biên đóng sớm Servo** (`Feeder.cpp`) | `Feeder.h` ghi chú `OVERSHOOT_MARGIN = 0.85f`, nhưng `Feeder.cpp` (dòng 3) đang gán `1.00f` | Dễ xả dư thức ăn (overshoot) nếu hạt rơi quán tính sau khi đóng cửa, tác động chỉ tiêu sai số ≤ ±10% | Đo đủ 20 lần; nếu sai số dương vượt 10%, tinh chỉnh lại `OVERSHOOT_MARGIN` về `0.85f–0.90f` trên nhánh firmware |
| **Độ trễ đo lượng ăn** (`main.cpp`) | `DEMO_MODE = true` đặt `MEAL_MEASURE_DELAY = 30 s` (chế độ thật là `15 phút`) | Rút ngắn thời gian thu thập kịch bản nhiều bữa liên tiếp để test Z-score | Giữ `DEMO_MODE = true` trong quá trình mô phỏng Wokwi và quay video demo |
| **Chu kỳ đọc cân hộp** (`main.cpp`) | `WEIGHT_INTERVAL = 3000 ms` kết hợp `debounceSamples = 3` của `FoodAlertService` | Cần 3 mẫu liên tiếp (tổng 9 s) dưới `200 g` mới phát sự kiện `low_food` | Khi test trên thanh trượt Wokwi, giữ mức khối lượng dưới `200 g` tối thiểu 10 giây để thấy sự kiện kích hoạt |
| **Nhiễu mạng Broker công cộng** (`secrets.example.h`) | Dùng chung `broker.hivemq.com:1883` không định tuyến riêng | Độ trễ `cmd → ack` có thể xuất hiện gai đột biến (jitter) theo giờ cao điểm | Ghi đủ 20 mẫu, báo cáo đồng thời giá trị Trung bình (`TB`), phân vị `P95` và `Max` thay vì chỉ lấy 1 mẫu lẻ |

> [!TIP]
> **Thứ tự kiểm tra nhanh trước khi chốt số liệu Mốc 2:** Chạy `mqtt_logger.py` chế độ `listen` trước để xác nhận ESP32/Wokwi đã bắn đúng topic `ce339/N10/feeder/01/telemetry` mỗi 10 giây, sau đó mới chạy chế độ `benchmark` (20 lệnh) và cuối cùng chạy `evaluate_metrics.py` để xuất bảng kết quả sạch cho `README.md`.

<details>
<summary><strong>Checklist nghiệm thu nhanh phần việc SV4 (bấm để mở rộng)</strong></summary>

- [x] Hoàn thiện C++ `AnomalyDetector` (Sliding Z-score, chống ô nhiễm nền khi bỏ ăn liên tiếp)
- [x] Hoàn thiện C++ `FoodAlertService` (Hysteresis `200 g / 230 g` + Debounce `3` mẫu)
- [x] Biên dịch kiểm chứng C++17 sạch cảnh báo (`-Wall -Wextra`) & pass unit test
- [x] Hoàn thiện bộ kiểm thử mô phỏng Python (`zscore_simulator.py`, `hysteresis_test.py`) + xuất dữ liệu CSV đối chứng
- [x] Hoàn thiện công cụ đo thực tế qua MQTT (`mqtt_logger.py`) và script chấm chỉ tiêu tự động (`evaluate_metrics.py`)
- [x] Cập nhật tài liệu kỹ thuật SV4 trong `README.md` và nhật ký vùng XANH trong `docs/ai-log.md`
- [ ] Chạy đo 20 lần thực tế trên Wokwi/ESP32 sau khi SV1 & SV2 hoàn tất nhánh FreeRTOS + MQTT
- [ ] Tổng hợp số liệu cuối cùng vào thư mục `data/`, viết báo cáo và slide bảo vệ (Mốc 3)

</details>

## Cấu trúc thư mục

```
ce339-N10-pet-feeder/
├── firmware/    # Project PlatformIO cho ESP32 + diagram.json, wokwi.toml (mô phỏng VS Code)
├── wokwi/       # Bản xuất cho wokwi.com (link nộp bài)
├── dashboard/   # Web MQTT qua WebSocket hoặc flow Node-RED
├── backend/     # Backend TH4 + SQLite
├── ai/          # Script/notebook z-score, dữ liệu kiểm thử
├── data/        # CSV số liệu đo
└── docs/        # Báo cáo, sơ đồ, nhật ký AI
```

---

## Chuẩn bị môi trường

### Phần mềm cần cài

| Phần mềm | Dùng để | Tải về | Kiểm tra đã cài |
|---|---|---|---|
| **Git** | Quản lý mã nguồn (bắt buộc) | Windows: [git-scm.com/download/win](https://git-scm.com/download/win) · macOS: `xcode-select --install` · Ubuntu: `sudo apt install git` | `git --version` |
| **VS Code** | Viết code | [code.visualstudio.com](https://code.visualstudio.com/) | `code --version` |
| **PlatformIO IDE** (extension VS Code) | Build, nạp firmware ESP32 | Trong VS Code: Extensions (`Ctrl+Shift+X`) → tìm *PlatformIO IDE* → Install | Biểu tượng PlatformIO (đầu kiến) xuất hiện ở thanh bên trái |
| **Wokwi for VS Code** (tuỳ chọn) | Mô phỏng cục bộ | Extensions → tìm *Wokwi Simulator* → Install (cần license miễn phí) | Lệnh `Wokwi: Start Simulator` có trong `Ctrl+Shift+P` |
| **Python 3.10+** | Backend TH4, script AI | [python.org/downloads](https://www.python.org/downloads/) (Windows: tick *Add python.exe to PATH*) | `python --version` |

> Khi cài Git trên Windows, giữ các lựa chọn mặc định. Bộ cài kèm sẵn **Git Bash**. Cài xong phải **đóng và mở lại** PowerShell / VS Code thì lệnh `git` mới nhận.

### Chạy lệnh ở đâu

Mỗi khối lệnh trong README đều ghi rõ terminal cần dùng:

| Nhãn | Mở bằng cách |
|---|---|
| **PowerShell** (Windows) | Nhấn `Win`, gõ *PowerShell*, Enter. Hoặc trong VS Code: `` Ctrl+` `` |
| **Git Bash** (Windows) | Chuột phải trong thư mục → *Open Git Bash here* |
| **Terminal** (macOS / Linux) | Ứng dụng Terminal có sẵn. Dùng chung lệnh với Git Bash |
| **PlatformIO CLI** | VS Code → biểu tượng PlatformIO → *Quick Access* → *Miscellaneous* → **PlatformIO Core CLI** |

Lệnh `git ...` giống nhau ở mọi terminal. Chỉ các lệnh thao tác file (sao chép, tìm kiếm) là khác nhau, nên README ghi cả hai phiên bản.

---

## Cách chạy

### Mô phỏng trên Wokwi (VS Code)
`platformio.ini` có 2 môi trường build:
- `esp32doit-devkit-v1`: phần cứng thật (mặc định).
- `wokwi`: bản mô phỏng (cờ `WOKWI_SIM`). Tự dùng Wi-Fi `Wokwi-GUEST`, bỏ RTC, dùng hệ số cân của Wokwi.

1. Cài extension **Wokwi Simulator**. Lần đầu: `Ctrl+Shift+P` → **Wokwi: Request a New License** (miễn phí).
2. Build bản mô phỏng.

   **PlatformIO CLI**, chạy trong thư mục `firmware/`:
   ```bash
   pio run -e wokwi
   ```
   Hoặc trong VS Code: thanh trạng thái dưới cùng → chọn môi trường `env:wokwi` → bấm ✓.
3. `Ctrl+Shift+P` → **Wokwi: Start Simulator**. Extension đọc `firmware/wokwi.toml` và `firmware/diagram.json`.
4. Bấm vào load cell để kéo thanh trượt khối lượng. Bấm nút **FEED** để cho ăn.

### Mô phỏng trên wokwi.com (bản web, link nộp bài)
Thư mục [`wokwi/`](wokwi/) chứa sẵn đúng bộ file wokwi.com cần: `sketch.ino`, các file `.h/.cpp`, `diagram.json`, `libraries.txt`. Tạo dự án ESP32 mới trên wokwi.com rồi tạo từng file cùng tên, dán nội dung vào. Chi tiết xem [`wokwi/README.md`](wokwi/README.md).

Link dự án: _[điền link Wokwi]_

**Kịch bản demo trên Wokwi** (gõ lệnh vào ô nhập của Serial Monitor):

| Muốn thấy | Làm |
|---|---|
| Xả theo gram | Gửi `config` có `grams_per_meal`, bấm nút FEED hoặc gửi `cmd`. Hộp ảo giảm, khay ảo tăng |
| Lượng ăn + z-score | Mỗi bữa thú ăn 90% khẩu phần. Sau 5 bữa z-score bắt đầu chấm điểm |
| Phát hiện bỏ ăn | `eat 20` rồi cho ăn thêm 1 bữa → event `anomaly` (z ≈ −8). `eat 90` để trở lại bình thường |
| Cảnh báo sắp hết | `stock 110` rồi cho ăn 1 bữa → hộp < 100 g → event `low_food` `active:true`. `stock 1000` → `active:false` |
| Gửi bù | `net_off`, chờ khoảng 1 phút, `net_on` |

Để thanh trượt của cả hai load cell ở **0**: khối lượng hộp và khay do firmware giả lập (tồn kho ảo mặc định 1000 g).

### Firmware
1. Cài **VS Code + PlatformIO IDE** (xem [Chuẩn bị môi trường](#chuẩn-bị-môi-trường)).
2. Trong VS Code: **File → Open Folder** → chọn thư mục `firmware/`. PlatformIO sẽ tự tải thư viện ở lần mở đầu tiên.
3. Tạo file bí mật từ file mẫu, rồi mở `secrets.h` để điền Wi-Fi + thông tin broker. File này đã được `.gitignore` chặn, **không commit**.

   **PowerShell**, chạy ở thư mục gốc repo:
   ```powershell
   Copy-Item firmware\src\secrets.example.h firmware\src\secrets.h
   ```
   **Git Bash / Terminal**, chạy ở thư mục gốc repo:
   ```bash
   cp firmware/src/secrets.example.h firmware/src/secrets.h
   ```
4. Build, nạp và mở Serial Monitor. Cách dễ nhất là dùng các nút ✓ (Build), → (Upload), 🔌 (Monitor) ở thanh trạng thái dưới cùng VS Code. Hoặc dùng lệnh:

   **PlatformIO CLI**, chạy trong thư mục `firmware/`:
   ```bash
   pio run -e esp32doit-devkit-v1             # build bản phần cứng thật
   pio run -e esp32doit-devkit-v1 -t upload   # nạp xuống ESP32 (cắm cáp USB)
   pio device monitor                         # xem Serial, thoát bằng Ctrl+C
   ```
   > Lệnh `pio` chỉ có trong **PlatformIO Core CLI**. Chạy ở PowerShell thường sẽ báo *"pio is not recognized"*.

### Kiểm tra MQTT (chưa có dashboard)
Dùng [MQTTX](https://mqttx.app/) hoặc [HiveMQ WebSocket Client](https://www.hivemq.com/demos/websocket-client/):
- Kết nối `broker.hivemq.com`, rồi subscribe `ce339/N10/feeder/01/#`.
- Sau khoảng 10 s phải thấy `telemetry`, ngoài ra có `status` = `online` và `state`.
- Gửi lệnh thử: publish vào `ce339/N10/feeder/01/cmd` nội dung `{"id":1,"action":"feed","grams":20}`, sau đó phải thấy các bản tin `ack`.

### Backend + Dashboard
- Broker: `broker.hivemq.com` — ESP32/backend dùng TCP `1883`, dashboard dùng WebSocket `wss://broker.hivemq.com:8884/mqtt` (sửa trong `dashboard/public/config.js`).
- Payload chi tiết từng topic: [`docs/mqtt-payload.md`](docs/mqtt-payload.md).

**PowerShell / Terminal**, chạy ở thư mục gốc repo:
```bash
cd backend
python -m venv .venv
.venv\Scripts\activate          # macOS/Linux: source .venv/bin/activate
pip install -r requirements.txt
uvicorn main:app --host 0.0.0.0 --port 8000
```
- Dashboard: <http://localhost:8000/> — Swagger API: <http://localhost:8000/docs>
- Lịch sử lưu trong `backend/petfeeder.db` (bảng `telemetry`, `meals`, `events`, `commands`).
- Xuất CSV: `http://localhost:8000/export/<telemetry|meals|events|commands>.csv?hours=24`
- Chỉ tiêu đo (chu kỳ telemetry, độ trễ cmd→ack, sai số xả): `http://localhost:8000/api/stats/kpi?hours=24`

Chưa có ESP32 thì chạy thiết bị giả lập (terminal khác, thư mục gốc repo):
```bash
python tools/sim_feeder.py                 # thêm --period 2 --meal-delay 10 để test nhanh
python tools/latency_test.py --n 20        # đo độ trễ lệnh 20 lần, lưu data/latency_*.csv
```

---

## Quy trình làm việc

### Thiết lập lần đầu (mỗi thành viên làm một lần)

0. **Cài Git** nếu máy chưa có (xem [Chuẩn bị môi trường](#chuẩn-bị-môi-trường)). Kiểm tra bằng lệnh sau. Nếu báo *"git is not recognized"* thì Git chưa được cài, hoặc cần mở lại terminal.

   **PowerShell / Git Bash / Terminal:**
   ```bash
   git --version
   ```
1. **Đặt tên và email cho Git.** Email phải **trùng với email đã xác minh trên tài khoản GitHub** (GitHub → Settings → Emails). Sai email thì commit không được tính cho bạn.

   **PowerShell / Git Bash / Terminal:**
   ```bash
   git config --global user.name "Họ Tên Thật"
   git config --global user.email "email-dang-ky-GitHub@..."
   ```
   Kiểm tra lại:

   **PowerShell:**
   ```powershell
   git config --global --list | Select-String "user\."
   ```
   **Git Bash / Terminal:**
   ```bash
   git config --global --list | grep user.
   ```
2. **Chấp nhận lời mời vào repo** qua email hoặc tại [github.com/notifications](https://github.com/notifications).
3. **Clone repo về máy.** Chạy ở thư mục bạn muốn đặt project, ví dụ `C:\Users\<tên>\`. Lần đầu push/clone, Git sẽ mở cửa sổ đăng nhập GitHub qua trình duyệt, cứ đăng nhập bình thường.

   **PowerShell / Git Bash / Terminal:**
   ```bash
   git clone https://github.com/Duytrg7/ce339-N10-pet-feeder.git
   cd ce339-N10-pet-feeder
   ```
4. **Tạo file bí mật** `secrets.h` từ file mẫu: xem bước 3 ở mục [Firmware](#firmware).

### Mỗi lần làm một việc mới

**PowerShell / Git Bash / Terminal**, chạy ở thư mục gốc repo:
```bash
git checkout main
git pull                                  # lấy code mới nhất
git checkout -b feat/ten-viec             # ví dụ: feat/mqtt-service
# ... code ...
git add .
git status                                # kiểm tra: không có secrets.h, .pio
git commit -m "Mô tả ngắn việc đã làm"
git push -u origin feat/ten-viec
```

Sau đó lên GitHub mở **Pull Request** vào `main`. Cần một thành viên khác review rồi mới merge.

### Quy tắc

- **Không push thẳng `main`.** Đặt tên branch theo việc: `feat/...` cho tính năng mới, `fix/...` cho sửa lỗi, `docs/...` cho tài liệu.
- **Commit nhỏ, thường xuyên, mô tả rõ việc đã làm.** Lịch sử commit là căn cứ đánh giá đóng góp từng người.
- **Code có dùng AI** thì ghi vào mục [Sử dụng AI](#sử-dụng-ai) và `docs/ai-log.md`.
- **Kiểm tra đóng góp:** chạy `git shortlog -sne --all` ở thư mục gốc repo (PowerShell / Git Bash / Terminal đều được). Mỗi người chỉ được có **một dòng**. Một người hiện 2 dòng nghĩa là đã commit bằng tên hoặc email khác, cần đặt lại theo bước 1.

---

## Sử dụng AI

Theo quy định **vùng XANH** của môn học:

| Phần | Công cụ AI | Mức độ | Người kiểm tra |
|---|---|---|---|
| `firmware/src/MqttService.h/.cpp` | Claude (Anthropic) | Sinh toàn bộ | _[tên SV]_ |
| `firmware/src/main.cpp`: chuyển Firebase → MQTT, chống dội nút, LED trạng thái | Claude (Anthropic) | Sửa từ code cũ của nhóm | _[tên SV]_ |
| `firmware/src/TimeService.*`, `FeedSchedule.h`: ưu tiên NTP, bản Wokwi, getter lịch | Claude (Anthropic) | Sửa từ code cũ của nhóm | _[tên SV]_ |
| `firmware/diagram.json`, `wokwi.toml`, `platformio.ini` | Claude (Anthropic) | Sinh toàn bộ | _[tên SV]_ |
| `README.md`, `docs/design.md` | Claude (Anthropic) | Sinh bản nháp, nhóm chỉnh sửa | _[tên SV]_ |
| `ScaleTask` (task FreeRTOS đọc cân, giả lập khối lượng Wokwi), lọc trung vị/EMA trong `WeightSensor`, theo dõi thời gian mở cửa trong `Feeder` | Claude (Anthropic) | Sinh toàn bộ / sửa từ code cũ | _[tên SV]_ |
| `MqttService` theo `docs/mqtt-payload.md`; ghép `FoodAlertService` + `AnomalyDetector` vào `main.cpp`; lưu lịch sử z-score vào NVS | Claude (Anthropic) | Sửa từ code của nhóm | _[tên SV]_ |
| `backend/db.py`, `ai/mqtt_logger.py`, `ai/evaluate_metrics.py`: tính chu kỳ theo `uptime_ms` | Claude (Anthropic) | Sửa từ code của nhóm | _[tên SV]_ |
| Module C++ `AnomalyDetector` (Sliding Z-score cho ESP32) | Gemini | Sinh khung code, công thức & unit test | Đặng Quang Huy |
| Module C++ `FoodAlertService` (Hysteresis + Debounce) | Gemini | Sinh khung code & unit test trạng thái | Đặng Quang Huy |
| Bộ script Python mô phỏng & đo chỉ tiêu (`ai/*.py`) | Gemini | Sinh script mô phỏng, MQTT logger & tổng hợp CSV | Đặng Quang Huy |
| Tài liệu kỹ thuật SV4 trong `README.md` & `docs/ai-log.md` | Gemini | Soạn thảo và chuẩn hóa định dạng Markdown | Đặng Quang Huy |

Nhật ký AI chi tiết: [`docs/ai-log.md`](docs/ai-log.md)

---

## Mốc nộp

| Mốc | Thời điểm | Nội dung | Trạng thái |
|---|---|---|---|
| Đăng ký | Tuần 2 | Chọn đề, lập nhóm, phân vai | ✔ |
| Mốc 1 | Tuần 7 | Sơ đồ khối, Wokwi bản đầu, cây topic, bảng chỉ tiêu | ✔ |
| Mốc 2 | Tuần 11 | Cấp Bắt buộc chạy đầu–cuối, số liệu đo | ☐ |
| Mốc 3 | Tuần 14–15 | AI + Mở rộng, báo cáo, slide, video demo | ☐ |
