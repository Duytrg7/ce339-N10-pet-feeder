# Thiết kế hệ thống – Máy cho thú cưng ăn tự động (CE339 – N10)

Tài liệu phục vụ **Mốc 1**: sơ đồ khối, sơ đồ nối dây Wokwi, cây topic MQTT, luồng giám sát / điều khiển và bảng chỉ tiêu.

---

## 1. Sơ đồ khối

```mermaid
flowchart LR
    subgraph DEV["Thiết bị – ESP32"]
        direction TB
        SENS["Đọc cân<br/>2 × HX711 + load cell<br/>(3 s/lần)"]
        CTRL["Điều khiển<br/>lịch NTP · nút nhấn · lệnh MQTT"]
        FEED["Feeder<br/>servo xả theo gram"]
        MQ["MqttService<br/>PubSubClient"]
        SENS --> CTRL --> FEED
        SENS --> MQ
        CTRL <--> MQ
    end

    BTN["Nút FEED"] --> CTRL
    FEED --> SERVO["Servo cửa xả"]
    CTRL --> BUZ["Buzzer"]
    MQ --> LED["LED MQTT"]

    MQ <-->|"MQTT/TCP 1883"| BROKER[("Broker công cộng<br/>broker.hivemq.com")]
    BROKER <-->|"MQTT/WebSocket"| DASH["Dashboard web"]
    BROKER -->|"subscribe"| BE["Backend TH4<br/>SQLite + CSV"]
```

| Khối | Vai trò |
|---|---|
| ESP32 | Đọc cân, chạy lịch, điều khiển servo, giao tiếp MQTT |
| HX711 + load cell (hộp chứa) | Lượng thức ăn còn trong kho; feedback khi xả theo gram |
| HX711 + load cell (khay) | Lượng thức ăn trên khay → tính lượng thú đã ăn |
| Servo | Đóng/mở cửa xả |
| Nút FEED | Cho ăn tại chỗ (có chống dội 50 ms) |
| Buzzer | Báo giờ ăn |
| LED MQTT | Sáng khi ESP32 đã kết nối broker |
| Broker MQTT | Trung gian duy nhất giữa thiết bị và phía người dùng (Wokwi không cho kết nối vào ESP32) |
| Dashboard | Hiển thị telemetry, gửi lệnh `cmd`, chỉnh `config` |
| Backend TH4 | Lưu lịch sử bữa ăn (SQLite), xuất CSV để đo đạc và làm phần AI |

---

## 2. Sơ đồ nối dây (Wokwi)

File: [`firmware/diagram.json`](../firmware/diagram.json) — mở bằng extension **Wokwi Simulator** trong VS Code.

| Linh kiện | Chân linh kiện | Chân ESP32 | Ghi chú |
|---|---|---|---|
| HX711 hộp chứa (`wokwi-hx711`, 5kg) | VCC / GND | 3V3 / GND | |
| | DT | GPIO 25 | |
| | SCK | GPIO 33 | |
| HX711 khay (`wokwi-hx711`, 5kg) | VCC / GND | 3V3 / GND | |
| | DT | GPIO 23 | |
| | SCK | GPIO 22 | |
| Servo (`wokwi-servo`) | PWM | GPIO 32 | Góc mở 45° |
| | V+ / GND | 5V / GND | |
| Nút FEED (`wokwi-pushbutton`) | 1.l / 2.l | GPIO 18 / GND | `INPUT_PULLUP`, nhấn = LOW |
| Buzzer (`wokwi-buzzer`) | 2 (+) / 1 (−) | GPIO 17 / GND | Passive, PWM kênh 7 |
| LED MQTT (`wokwi-led`) + điện trở 220 Ω | A qua R / C | GPIO 4 / GND | |
| RTC DS1302 *(chỉ phần cứng thật)* | CLK / DAT / RST | GPIO 14 / 27 / 26 | Wokwi không có linh kiện này |

**Khác biệt giữa Wokwi và phần cứng thật** (chọn bằng môi trường build trong `platformio.ini`):

| | `esp32doit-devkit-v1` (thật) | `wokwi` (cờ `WOKWI_SIM`) |
|---|---|---|
| Wi-Fi | Lấy từ `secrets.h` | Luôn dùng `Wokwi-GUEST` |
| Nguồn thời gian | NTP, dự phòng RTC DS1302 | Chỉ NTP |
| Hệ số cân | 410,13 / −374,17 (đã hiệu chuẩn) | 0,42 (load cell 5kg của Wokwi: 0–5 kg ↔ raw 0–2100) |

> **Hạn chế mô phỏng:** khối lượng trên Wokwi đặt bằng thanh trượt và không tự giảm khi servo mở, nên chế độ xả theo gram sẽ hết thời gian chờ (15 s). Khi demo, kéo thanh trượt hộp chứa xuống trong lúc servo mở. Mốc 2 sẽ thêm chế độ giả lập khối lượng.

---

## 3. Cây topic MQTT

Tiền tố bắt buộc: **`ce339/N10/feeder/01/`**

```
ce339/N10/feeder/01/
├── telemetry   ESP → broker   10 s/lần          QoS 0
├── state       ESP → broker   khi thay đổi      QoS 0  retained
├── status      ESP → broker   online / LWT      QoS 1  retained
├── event       ESP → broker   khi có sự kiện    QoS 0
├── ack         ESP → broker   phản hồi cmd      QoS 0
├── cmd         broker → ESP   lệnh điều khiển   QoS 1 (subscribe)
└── config      broker → ESP   cấu hình          QoS 1 (subscribe)  retained
```

> PubSubClient chỉ publish được QoS 0; QoS 1 áp dụng cho chiều subscribe và cho bản tin LWT.

### Payload

**`telemetry`**
```json
{"ts":1762588800,"uptime_ms":123456,"hopper_g":812.4,"tray_g":35.0,"food":"PRESENT","feeding":false,"rssi":-58}
```
`ts` = epoch (giây) theo NTP, bằng `0` nếu chưa đồng bộ. `food` ∈ `PRESENT` / `EMPTY` / `UNKNOWN`.

**`state`** (retained)
```json
{"ts":1762588800,"uptime_ms":123456,"feeding":false,"lastFed":"07:30","gramsPerMeal":25.0,"feed0":{"h":7,"m":30},"feed1":{"h":18,"m":0}}
```

**`status`** (retained): chuỗi `online` khi kết nối, broker tự đổi thành `offline` (LWT) khi ESP32 mất kết nối quá ~23 s (1,5 × keep-alive 15 s).

**`event`**
```json
{"type":"dispensed","mealId":"2026-11-08_07-30-00_schedule","time":"07:30","target_g":25.0,"actual_g":24.1,"trayBefore_g":3.2,"ts":...,"uptime_ms":...}
{"type":"meal_consumed","mealId":"2026-11-08_07-30-00_schedule","time":"07:30","consumed_g":20.5,"trayAfter_g":6.8,"ts":...,"uptime_ms":...}
{"type":"food_state","where":"hopper","state":"EMPTY","ts":...,"uptime_ms":...}
```

**`cmd`** → ESP
```json
{"id":17,"action":"feed","grams":20}
```
`id` do dashboard tự tăng, dùng để ghép với `ack` khi đo độ trễ. `grams` hợp lệ: 5–300.

**`ack`**
```json
{"id":17,"status":"accepted","uptime_ms":125001}
```
Thứ tự trạng thái một lệnh: `accepted` → `feeding` (hoặc `fallback_feeding` khi hộp chứa không có số đo) → `done` / `done_fallback`.
Lỗi: `error_busy`, `error_invalid_grams`, `error_bad_json`, `error_unknown_action`.

**`config`** → ESP (retained, gửi một phần cũng được)
```json
{"feed0":{"h":7,"m":30},"feed1":{"h":18,"m":0},"gramsPerMeal":25}
```
ESP32 lưu vào NVS. Vì là retained, mỗi lần ESP32 kết nối lại sẽ nhận ngay cấu hình gần nhất.

---

## 4. Luồng giám sát

```mermaid
sequenceDiagram
    participant LC as Load cell (HX711)
    participant ESP as ESP32
    participant B as Broker
    participant D as Dashboard
    participant BE as Backend

    loop mỗi 3 s
        LC->>ESP: khối lượng hộp + khay (lọc 5 mẫu)
    end
    loop mỗi 10 s
        ESP->>B: telemetry
        B-->>D: telemetry
        B-->>BE: telemetry → SQLite
    end
    ESP->>B: event food_state (khi đổi trạng thái)
    ESP->>B: event dispensed / meal_consumed (sau mỗi bữa)
```

## 5. Luồng điều khiển

```mermaid
sequenceDiagram
    participant D as Dashboard
    participant B as Broker
    participant ESP as ESP32
    participant S as Servo

    D->>B: cmd {"id":17,"action":"feed","grams":20}
    B->>ESP: cmd
    ESP->>B: ack {"id":17,"status":"accepted"}
    ESP->>S: mở cửa xả
    ESP->>B: ack feeding · state feeding=true
    S-->>ESP: cân hộp giảm đủ 20 g → đóng
    ESP->>B: ack done · state feeding=false · event dispensed
    B-->>D: ack / state / event
    Note over D: độ trễ = lúc nhận ack "accepted" − lúc gửi cmd (cùng id)

    D->>B: config (retained) {"feed0":{"h":7,"m":30}}
    B->>ESP: config → lưu NVS → state
```

Ưu tiên khi có xung đột: lịch, nút và lệnh MQTT đều đi qua cùng một hàm `startFeed()`. Khi máy đang xả, mọi yêu cầu mới bị từ chối (`error_busy` với lệnh MQTT, bỏ qua với nút và lịch).

---

## 6. Bảng chỉ tiêu

| Chỉ tiêu | Mục tiêu | Cách đo |
|---|---|---|
| Chu kỳ gửi telemetry | Sai lệch ≤ 5% (10 s ± 0,5 s) | Hiệu `uptime_ms` giữa các bản tin liên tiếp, ≥ 100 mẫu |
| Độ trễ lệnh dashboard → ESP32 | ≤ 2 s | 20 lần: thời điểm gửi `cmd` so với lúc nhận `ack accepted` cùng `id` |
| Sai số xả theo gram | ≤ ±10% | 20 lần: `target_g` so với `actual_g` trong event `dispensed` (phần cứng thật) |
| Cảnh báo hết thức ăn | Không báo lặp quanh ngưỡng | Cho khối lượng dao động 0–60 g; đếm số event `food_state` (ngưỡng trễ 5 g / 50 g) |
| Online/offline | Báo `offline` khi mất kết nối | Tắt mô phỏng; `status` đổi sang `offline` trong ≤ 30 s |
| z-score bỏ ăn *(Mốc 3)* | Báo cáo tỉ lệ phát hiện / báo giả | Bộ kịch bản bữa ăn bình thường + bất thường |
