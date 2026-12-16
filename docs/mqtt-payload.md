# Hợp đồng payload MQTT (đã thống nhất, firmware đã làm theo)

Bổ sung chi tiết JSON cho cây topic trong README. Tên trường kế thừa dữ liệu Firebase cũ
(`mealLogs`, `command/feedNow`, `schedule`, `config/gramsPerMeal`) để firmware chuyển đổi ít nhất.

Gốc: `ce339/N10/feeder/01/` — mọi payload là JSON UTF-8 (trừ `status`).
`ts` = epoch giây theo NTP của ESP32 (có thể 0 nếu chưa đồng bộ giờ).

## ESP32 → broker

### `telemetry` (QoS 0, mỗi 10 s)
```json
{"ts": 1796280600, "hopper_g": 812.4, "tray_g": 3.1}
```

### `state` (QoS 1, **retained**, gửi khi có thay đổi + lúc kết nối)
```json
{
  "feeding": false,
  "food_state": "PRESENT",
  "grams_per_meal": 25.0,
  "schedule": [{"h": 7, "m": 0}, {"h": 18, "m": 30}],
  "low_food": false
}
```
`food_state`: `PRESENT` | `EMPTY` | `UNKNOWN` (giống `WeightSensor::FoodState`).

### `status` (QoS 1, **retained**, LWT)
Chuỗi thuần `online` / `offline`.

### `event` (QoS 1)
| `type` | Trường thêm |
|---|---|
| `feed` | `meal_id`, `source` (`schedule`/`manual`/`button`), `target_g`, `dispensed_g`, `tray_before_g` |
| `meal_consumed` | `meal_id`, `consumed_g`, `tray_after_g` |
| `low_food` | `active` (true khi vào cảnh báo, false khi thoát — hysteresis), `hopper_g` |
| `anomaly` | `meal_id`, `consumed_g`, `z` (z-score), `threshold` |

```json
{"ts": 1796280600, "type": "feed", "meal_id": "2026-12-03_07-00-00_schedule",
 "source": "schedule", "target_g": 25, "dispensed_g": 24.1, "tray_before_g": 3.2}
{"ts": 1796280630, "type": "meal_consumed", "meal_id": "2026-12-03_07-00-00_schedule",
 "consumed_g": 22.8, "tray_after_g": 4.5}
```
`meal_id` giữ định dạng `makeMealId()` hiện có.

### `ack` (QoS 1) — trả lời mỗi `cmd`, có thể nhiều lần cho cùng `id`
```json
{"id": 17, "result": "accepted"}
{"id": 17, "result": "done", "dispensed_g": 19.6}
```
`result`: `accepted` → `done` / `done_fallback`, hoặc `error_busy` / `error_invalid_grams`
(giống các trạng thái `command/feedNow/status` cũ).
Độ trễ lệnh = thời điểm backend nhận `ack accepted` − thời điểm nhận `cmd` (cùng một đồng hồ).

## Dashboard → broker

### `cmd` (QoS 1, không retained)
```json
{"id": 17, "action": "feed", "grams": 20}
```
`id` tăng dần / duy nhất (dashboard dùng `Date.now()`).

### `config` (QoS 1, **retained**) — luôn gửi **toàn bộ** object
```json
{"grams_per_meal": 25.0, "schedule": [{"h": 7, "m": 0}, {"h": 18, "m": 30}],
 "low_food_g": 100, "low_food_hyst_g": 20}
```
ESP32 kiểm tra hợp lệ (5–300 g/bữa), lưu NVS, rồi publish lại `state`.


## Ghi chú triển khai (firmware)

- **Trường thêm** (bên nhận bỏ qua nếu không dùng):
  - Mọi bản tin ESP32 gửi đều có `uptime_ms` (đồng hồ chạy của ESP32). **Chu kỳ telemetry tính theo trường này**, vì Wokwi chạy chậm hơn thời gian thực và bản tin gửi bù tới dồn một lúc.
  - `telemetry` có thêm `food_state`, `feeding`, `rssi`.
  - `event` có thêm `time` (`"HH:MM"` của bữa). `low_food` có thêm `threshold_g`. `anomaly` có thêm `mean_g`, `std_g`, `samples`.
  - `state` có thêm `last_fed`, `low_food_g`, `low_food_hyst_g`.
- **Gửi bù:** `telemetry` và `event` tạo ra lúc mất kết nối được xếp hàng (60 bản tin) và gửi lại khi có mạng, kèm `"queued": true`. `ack` và `state` không xếp hàng.
- **QoS:** thư viện PubSubClient chỉ publish được QoS 0. QoS 1 áp dụng cho chiều ESP32 subscribe (`cmd`, `config`) và cho bản tin LWT.
- **`config`:** gửi thiếu trường nào thì giá trị đó giữ nguyên. Firmware vẫn nhận dạng cũ `feed0`/`feed1`/`gramsPerMeal`. Đổi `grams_per_meal` quá 20% thì đường nền z-score được học lại.
- **`anomaly`:** z-score trên `consumed_g`, cửa sổ 14 bữa, cần ≥ 5 bữa mới bắt đầu báo, báo khi `z ≤ −2`. Bữa bất thường không được đưa vào đường nền. Lịch sử lưu NVS, không mất khi khởi động lại.
- **`low_food`:** vào cảnh báo khi `hopper_g ≤ low_food_g`, thoát khi `hopper_g ≥ low_food_g + low_food_hyst_g`, mỗi chiều cần 3 lần đo liên tiếp (mỗi lần cách 3 s). Mặc định 100 g / 20 g.
