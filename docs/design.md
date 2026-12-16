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

> **Giả lập khối lượng trên Wokwi** (`ScaleTask`, chỉ bản `WOKWI_SIM`): thanh trượt Wokwi không tự đổi khi servo mở, nên firmware cộng thêm một khối lượng ảo vào số đọc:
> - **Hộp:** tồn kho ảo (mặc định 1000 g) − lưu lượng 30 g/s × thời gian cửa mở.
> - **Khay:** lượng đã rơi xuống − lượng thú đã ăn. Thú bắt đầu ăn 5 s sau khi xả xong, tốc độ 2 g/s, ăn 90% khẩu phần.
>
> Lệnh Serial để demo: `stock <g>` (nạp hộp), `eat <0–100>` (% khẩu phần thú sẽ ăn, ví dụ `eat 20` để tạo bữa bỏ ăn), `clean` (dọn khay), `sim` (xem trạng thái). Để thanh trượt cả hai cân ở 0.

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

Định dạng chi tiết từng topic là **hợp đồng chung của nhóm**: [`docs/mqtt-payload.md`](mqtt-payload.md). Firmware, backend, dashboard và script đo đều theo file đó.

Ví dụ nhanh (bản tin thật do firmware sinh ra):

```json
telemetry: {"ts":1797409561,"uptime_ms":100000,"hopper_g":812.4,"tray_g":3.1,"food_state":"PRESENT","feeding":false,"rssi":-60}
cmd:       {"id":17,"action":"feed","grams":20}
ack:       {"id":17,"result":"accepted","uptime_ms":105392}
ack:       {"id":17,"result":"done","dispensed_g":19.6,"uptime_ms":122365}
event:     {"type":"feed","meal_id":"2026-12-16_07-00-00_manual","source":"manual","target_g":20.0,"dispensed_g":19.6,"tray_before_g":3.2, ...}
event:     {"type":"anomaly","meal_id":"...","consumed_g":4.0,"z":-8.75,"threshold":-2.00,"mean_g":22.5,"std_g":0.4,"samples":5, ...}
config:    {"grams_per_meal":25,"schedule":[{"h":7,"m":0},{"h":18,"m":30}],"low_food_g":100,"low_food_hyst_g":20}
```

`status` (retained): `online` khi kết nối; broker tự đổi thành `offline` (LWT) khi ESP32 mất kết nối quá 1,5 × keep-alive (15 s trên phần cứng thật, 30 s trên Wokwi).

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
    ESP->>B: event low_food (vào / thoát cảnh báo, có hysteresis)
    ESP->>B: event feed / meal_consumed (sau mỗi bữa)
    ESP->>B: event anomaly (z-score ≤ −2 sau meal_consumed)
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
    ESP->>B: ack {"id":17,"result":"accepted"}
    ESP->>S: mở cửa xả
    ESP->>B: ack feeding · state feeding=true
    S-->>ESP: cân hộp giảm đủ 20 g → đóng
    ESP->>B: ack done (dispensed_g) · state feeding=false · event feed
    B-->>D: ack / state / event
    Note over D: độ trễ = lúc nhận ack "accepted" − lúc gửi cmd (cùng id)

    D->>B: config (retained) {"schedule":[{"h":7,"m":30}],"grams_per_meal":25}
    B->>ESP: config → lưu NVS → state
```

Ưu tiên khi có xung đột: lịch, nút và lệnh MQTT đều đi qua cùng một hàm `startFeed()`. Khi máy đang xả, mọi yêu cầu mới bị từ chối (`error_busy` với lệnh MQTT, bỏ qua với nút và lịch).

---

## 6. Bảng chỉ tiêu

| Chỉ tiêu | Mục tiêu | Cách đo |
|---|---|---|
| Chu kỳ gửi telemetry | Sai lệch ≤ 5% (10 s ± 0,5 s) | Hiệu `uptime_ms` giữa các bản tin liên tiếp, ≥ 100 mẫu |
| Độ trễ lệnh dashboard → ESP32 | ≤ 2 s | 20 lần: thời điểm gửi `cmd` so với lúc nhận `ack accepted` cùng `id` |
| Sai số xả theo gram | ≤ ±10% | 20 lần: `target_g` so với `dispensed_g` trong event `feed` (phần cứng thật, hoặc Wokwi có giả lập khối lượng) |
| Cảnh báo sắp hết thức ăn | Không báo lặp quanh ngưỡng | Cho khối lượng dao động quanh `low_food_g`; đếm số event `low_food` (hysteresis 100 g / 120 g, debounce 3 lần đo) |
| Online/offline | Báo `offline` khi mất kết nối | Tắt mô phỏng; `status` đổi sang `offline` trong ≤ 30 s |
| z-score bỏ ăn *(Mốc 3)* | Báo cáo tỉ lệ phát hiện / báo giả | Bộ kịch bản bữa ăn bình thường + bất thường |
