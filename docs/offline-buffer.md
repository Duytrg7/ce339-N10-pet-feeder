# Gửi bù khi mất kết nối (offline buffer)

Phụ trách: **SV2** · Mã nguồn: [`firmware/src/MqttService.h`](../firmware/src/MqttService.h), [`firmware/src/MqttService.cpp`](../firmware/src/MqttService.cpp), lệnh thử trong [`firmware/src/main.cpp`](../firmware/src/main.cpp)

---

## 1. Bài toán

Khi ESP32 mất Wi-Fi hoặc mất kết nối broker, các bản tin `telemetry` và `event` tạo ra trong lúc đó sẽ **mất**, nếu không có cơ chế lưu lại. Dashboard và backend sẽ có một khoảng trống dữ liệu. Nếu mất đúng lúc vừa cho ăn, nhật ký bữa ăn (`dispensed`, `meal_consumed`) cũng mất theo, kéo theo phần AI thiếu dữ liệu.

**Yêu cầu:** mất kết nối thì lưu tạm, có kết nối lại thì gửi bù **đúng thứ tự** và **giữ thời gian gốc**.

---

## 2. Thiết kế

### Bản tin nào được gửi bù

| Topic | Gửi bù? | Lý do |
|---|---|---|
| `telemetry` | ✅ | Dữ liệu chuỗi thời gian, cần đủ để vẽ biểu đồ và đo đạc |
| `event` | ✅ | Nhật ký bữa ăn, dữ liệu cho AI. Quan trọng nhất |
| `ack` | ❌ | Phản hồi lệnh. Gửi muộn vài phút thì dashboard đã hết chờ, không còn ý nghĩa |
| `state` | ❌ | Là bản tin retained, luôn được gửi lại ngay khi kết nối lại (`onMqttConnected`) |
| `status` | ❌ | Broker tự lo: phát `offline` nhờ LWT, ESP32 gửi `online` khi kết nối lại |

### Cấu trúc dữ liệu: hàng đợi vòng (ring buffer)

```
 queue[60]   ┌───┬───┬───┬───┬───┬───┬─────┬────┐
             │   │ A │ B │ C │ D │   │ ... │    │
             └───┴───┴───┴───┴───┴───┴─────┴────┘
                   ▲               ▲
                 qHead            qHead + qCount  (vị trí ghi tiếp theo)
                 (cũ nhất)
```

- Mảng **cố định 60 ô**, mỗi ô chứa topic và JSON đã serialize sẵn (tối đa 256 byte). Tổng khoảng 15 KB RAM, cấp phát một lần, **không dùng `malloc`/`new`**, nên không phân mảnh heap.
- `qHead` trỏ tới bản tin cũ nhất, `qCount` là số bản tin đang chờ. Vị trí ghi tiếp theo là `(qHead + qCount) % 60`, chỉ số quay vòng về 0 khi tới cuối mảng.
- **Khi đầy:** bỏ bản tin **cũ nhất** (`qHead++`) để nhận bản mới, đồng thời tăng biến đếm `qDropped`. Chọn giữ dữ liệu mới vì dữ liệu gần hiện tại có giá trị hơn.
- **Dung lượng:** 60 ô × 10 s/telemetry ≈ **10 phút** mất mạng. Lâu hơn thì phần đầu bị bỏ, và số bản tin bị bỏ được ghi lại.

### Đánh dấu dữ liệu gửi muộn

- Bản tin được tạo **lúc mất kết nối** có thêm `"queued": true`.
- `ts` và `uptime_ms` là thời điểm **tạo** bản tin, không phải lúc gửi. Backend sắp xếp theo `ts` thì chuỗi thời gian vẫn đúng.

---

## 3. Luồng hoạt động

```mermaid
sequenceDiagram
    participant M as main.cpp
    participant Q as MqttService (hàng đợi)
    participant B as Broker

    Note over M,B: Đang kết nối
    M->>Q: publishTelemetry()
    Q->>B: gửi thẳng

    Note over M,B: Mất Wi-Fi
    Q-->>Q: loop(): đóng socket cũ
    M->>Q: publishTelemetry() / publishDispensed()
    Q-->>Q: enqueue() + gắn "queued": true

    Note over M,B: Có Wi-Fi lại
    Q->>B: reconnect() → "online", subscribe
    M->>B: state (retained)
    loop mỗi vòng loop(), tối đa 5 bản
        Q->>B: flushQueue(): gửi bản cũ nhất trước
    end
    M->>Q: telemetry mới (khi còn backlog)
    Q-->>Q: xếp SAU backlog, không chen lên trước
```

---

## 4. Đọc code

### `publishJson()`: quyết định gửi thẳng hay xếp hàng

```cpp
bool online = connected();
if (!online && !queueable) return false;          // ack/state: bỏ

bool toQueue = queueable && (!online || qCount > 0);
if (toQueue && !online) doc["queued"] = true;     // đánh dấu gửi muộn
... serializeJson(doc, buf) ...
if (toQueue) { enqueue(qTopic, buf, n); return true; }

if (client.publish(...)) return true;
if (queueable) { enqueue(qTopic, buf, n); return true; }   // gửi lỗi giữa chừng → vẫn giữ
return false;
```

- **`qCount > 0`** là điều kiện để giữ đúng thứ tự: vừa có mạng lại nhưng còn bản tin cũ chưa gửi xong thì bản tin mới cũng phải xếp hàng phía sau.
- **Nhánh cuối:** kết nối có thể đứt đúng lúc đang gửi. Bản tin bị gửi lỗi vẫn được giữ lại, không mất.

### `connected()`: không tin hẳn vào `client.connected()`

```cpp
return WiFi.status() == WL_CONNECTED && client.connected();
```
Khi Wi-Fi vừa rớt, socket TCP chưa kịp phát hiện nên `client.connected()` có thể vẫn trả `true`. Gửi vào một socket đã chết thì bản tin mất. Vì vậy phải kiểm tra thêm trạng thái Wi-Fi.

### `loop()`: đóng socket khi mất Wi-Fi, gửi bù khi có lại

```cpp
if (WiFi.status() != WL_CONNECTED) {
    if (net.connected()) net.stop();   // KHÔNG gửi DISCONNECT
    return;
}
if (!client.connected()) { reconnect(); return; }
client.loop();
flushQueue();
```
Dùng `net.stop()` thay cho `client.disconnect()`. Gói DISCONNECT là cách "ngắt kết nối lịch sự": broker nhận được gói đó sẽ **không** phát LWT. Ở đây mình muốn broker vẫn báo `offline` khi thiết bị mất mạng thật.

### `enqueue()`: thêm vào cuối, đầy thì bỏ cũ nhất

```cpp
if (qCount == QUEUE_CAPACITY) { qHead = (qHead + 1) % QUEUE_CAPACITY; qCount--; qDropped++; }
uint16_t tail = (qHead + qCount) % QUEUE_CAPACITY;
memcpy(queue[tail].payload, payload, len);
qCount++;
```

### `flushQueue()`: gửi từ cũ tới mới, mỗi vòng tối đa 5 bản

```cpp
for (i = 0; i < FLUSH_PER_LOOP && qCount > 0; i++) {
    if (!client.publish(...queue[qHead]...)) return;   // lỗi → giữ lại, thử vòng sau
    qHead = (qHead + 1) % QUEUE_CAPACITY; qCount--;
}
```
Giới hạn 5 bản mỗi vòng để `loop()` không bị chặn lâu, vì servo, cân và nút nhấn vẫn phải chạy. Cách này cũng tránh dồn quá nhiều bản tin lên broker công cộng cùng lúc. Gửi bù 60 bản tin mất khoảng 12 vòng `loop()`.

---

## 5. Câu hỏi vấn đáp thường gặp

| Câu hỏi | Trả lời ngắn |
|---|---|
| Vì sao không dùng `std::queue` hay `std::vector`? | Chúng cấp phát bộ nhớ động. Chạy lâu trên MCU dễ phân mảnh heap. Mảng cố định thì biết trước dung lượng và không bao giờ hết bộ nhớ đột ngột |
| Mất điện thì dữ liệu trong hàng đợi có còn không? | **Không**, vì hàng đợi nằm trong RAM. Muốn giữ được qua mất điện thì phải lưu vào flash (LittleFS/NVS), nhưng flash có giới hạn số lần ghi. Đây là hạn chế được ghi trong báo cáo |
| Vì sao không gửi bù `ack`? | `ack` dùng để dashboard biết lệnh đã được nhận. Gửi muộn vài phút thì không còn ý nghĩa, và thiết bị mất mạng cũng không nhận được lệnh mới |
| Hàng đợi đầy thì sao? | Bỏ bản tin cũ nhất, đếm vào `qDropped`. Gõ lệnh `queue` trên Serial để xem số bản tin đang chờ và đã bị bỏ |
| Làm sao backend biết bản tin nào là gửi bù? | Bản tin có `"queued": true`, còn `ts` là thời điểm tạo. Sắp xếp theo `ts` thì chuỗi thời gian vẫn đúng |
| Muốn hàng đợi chứa 30 phút thì sửa gì? | Đổi `QUEUE_CAPACITY` thành 180 trong `MqttService.h`. RAM dùng thêm khoảng 31 KB, vẫn nằm trong 320 KB của ESP32 |
| Vì sao mỗi vòng chỉ gửi 5 bản? | Để không chặn `loop()` (cân, servo, nút vẫn phải chạy) và không dồn broker. Sửa ở `FLUSH_PER_LOOP` |

---

## 6. Cách thử trên Wokwi

Wokwi không cho tắt Wi-Fi từ bên ngoài, nên firmware có thêm lệnh Serial để **giả lập mất mạng**. Gõ lệnh vào ô nhập của Serial Monitor rồi Enter:

| Lệnh | Tác dụng |
|---|---|
| `net_off` | Ngắt Wi-Fi và không tự kết nối lại |
| `net_on` | Kết nối Wi-Fi lại |
| `queue` | In số bản tin đang chờ và đã bị bỏ |

**Kịch bản:**
1. Chạy mô phỏng, đợi `[MQTT] Connected`. Trên HiveMQ, subscribe `ce339/N10/feeder/01/#`.
2. Gõ `net_off`. Đợi khoảng 1 phút (thời gian mô phỏng), trong lúc đó kéo thanh trượt hopper vài lần.
   - Serial: `[QUEUE] +1 telemetry | đang chờ 1…6`
   - HiveMQ: không nhận gì thêm; sau vài giây tới khoảng 30 s thì `status` = `offline` (LWT)
3. Gõ `queue` để xem số bản tin đang chờ.
4. Gõ `net_on`.
   - Serial: `[MQTT] Connected` → `[QUEUE] Đã gửi bù xong N bản tin`
   - HiveMQ: `online`, `state`, rồi một loạt `telemetry` có `"queued":true` với `uptime_ms` tăng dần đều 10000 ms. Đó chính là các bản tin tạo ra lúc mất mạng.
5. Chụp màn hình bước 4 → `docs/img/c6-offline-buffer.png`.

### Kết quả kiểm thử

| Kiểm thử | Kết quả | Ghi chú |
|---|---|---|
| Test logic trên máy tính (giả lập Wi-Fi/broker, 6 trường hợp) | ✅ Đạt | Gửi thẳng; xếp hàng khi mất mạng; gửi bù đúng thứ tự, có `queued`; tràn 70 → giữ 60 mới nhất, bỏ 10; bản tin mới không chen trước backlog; gửi lỗi giữa chừng vẫn giữ lại |
| Wokwi: `net_off` khoảng 1 phút → `net_on` | _[điền]_ | Số bản tin gửi bù: _[điền]_, số bị bỏ: _[điền]_ |
