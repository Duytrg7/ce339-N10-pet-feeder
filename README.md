# Máy Cho Thú Cưng Ăn Tự Động – CE339 Nhóm N07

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
| SV1 – Firmware | _[điền]_ | _[điền]_ | Đọc 2 load cell + lọc trung vị/EMA, servo xả theo gram, task FreeRTOS, giả lập Wokwi, chống dội nút |
| SV2 – MQTT | _[điền]_ | _[điền]_ | Cây topic, telemetry JSON, cmd/ack, LWT + retained, config qua topic + NVS, gửi bù khi mất Wi-Fi |
| SV3 – Dashboard + Backend | _[điền]_ | _[điền]_ | Dashboard MQTT qua WebSocket / Node-RED, lưu lịch sử SQLite (backend TH4), xuất CSV |
| SV4 – AI + Đo đạc | _[điền]_ | _[điền]_ | z-score phát hiện bỏ ăn, cảnh báo hết thức ăn có hysteresis, kịch bản kiểm thử, đo chỉ tiêu, báo cáo |

---

## Sơ đồ khối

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
| LED | `wokwi-led` | Trạng thái online, cảnh báo |
| _(tuỳ chọn)_ OLED SSD1306 | `board-ssd1306` | Hiển thị tại chỗ |

> Trên Wokwi, khối lượng load cell được chỉnh bằng thanh trượt và không tự giảm khi servo mở. Firmware có chế độ `SIM_MODE` để giả lập hộp chứa giảm, khay tăng khi xả và khay giảm dần khi thú ăn. Bản phần cứng thật dùng thêm RTC DS1302 (Wokwi không có linh kiện này).

---

## Cây topic MQTT

Tiền tố bắt buộc: `ce339/N07/`

| Topic | Hướng | Retained | Nội dung |
|---|---|---|---|
| `ce339/N07/feeder/01/telemetry` | ESP → | – | `{"ts":..., "hopper_g":..., "tray_g":...}` mỗi 10 s |
| `ce339/N07/feeder/01/state` | ESP → | ✔ | Trạng thái: đang xả, lịch hiện tại, gram/bữa |
| `ce339/N07/feeder/01/status` | ESP → | ✔ | `online` / `offline` (LWT) |
| `ce339/N07/feeder/01/event` | ESP → | – | Nhật ký: `feed`, `meal_consumed`, `low_food`, `anomaly` |
| `ce339/N07/feeder/01/ack` | ESP → | – | Phản hồi lệnh kèm `id` để đo độ trễ |
| `ce339/N07/feeder/01/cmd` | → ESP | – | `{"id":17, "action":"feed", "grams":20}` |
| `ce339/N07/feeder/01/config` | → ESP | ✔ | Lịch cho ăn, gram/bữa, ngưỡng cảnh báo (lưu NVS) |

---

## Phạm vi thực hiện

### Bắt buộc
- [ ] Đọc 2 load cell bằng task FreeRTOS, lọc trung vị/EMA
- [ ] Gửi telemetry MQTT (JSON) mỗi 10 s
- [ ] Dashboard: biểu đồ khối lượng, nút cho ăn X gram, chỉnh lịch
- [ ] Cho ăn theo lịch NTP, xả theo gram có vòng kín bằng cân
- [ ] Cảnh báo sắp hết thức ăn có hysteresis
- [ ] **AI:** z-score trượt trên lượng ăn mỗi bữa, chạy trên ESP32, phát hiện bỏ ăn bất thường

### Mở rộng
- [ ] Online/offline bằng LWT + retained
- [ ] Nhận cấu hình qua topic `config`, lưu NVS, khôi phục sau `ESP.restart()`
- [ ] Lưu lịch sử bữa ăn vào SQLite qua backend TH4
- [ ] Mất Wi-Fi thì lưu tạm, có mạng thì gửi bù
- [ ] Chống dội nút nhấn

---

## Chỉ tiêu đo

| Chỉ tiêu | Mục tiêu | Cách đo | Kết quả |
|---|---|---|---|
| Chu kỳ gửi telemetry | Sai lệch ≤ 5% | Timestamp các bản tin tại backend | _chưa đo_ |
| Độ trễ lệnh dashboard → servo | ≤ 2 s | 20 lần, đối chiếu `cmd` và `ack` | _chưa đo_ |
| Sai số xả theo gram | ≤ ±10% | 20 lần, so mục tiêu với lượng xả thực | _chưa đo_ |
| Cảnh báo hết thức ăn | Không báo lặp quanh ngưỡng | Cho khối lượng dao động quanh ngưỡng | _chưa đo_ |
| z-score bỏ ăn | Báo cáo tỉ lệ phát hiện / báo giả | Bộ kịch bản bữa ăn bình thường + bất thường | _chưa đo_ |

Số liệu thô lưu trong `data/`.

---

## Cấu trúc thư mục

```
ce339-N07-pet-feeder/
├── firmware/    # Project PlatformIO cho ESP32
├── wokwi/       # diagram.json, wokwi.toml
├── dashboard/   # Web MQTT qua WebSocket hoặc flow Node-RED
├── backend/     # Backend TH4 + SQLite
├── ai/          # Script/notebook z-score, dữ liệu kiểm thử
├── data/        # CSV số liệu đo
└── docs/        # Báo cáo, sơ đồ, nhật ký AI
```

---

## Cách chạy

### Mô phỏng trên Wokwi
- Link dự án: _[điền link Wokwi]_
- Hoặc chạy cục bộ: cài extension **Wokwi for VS Code**, build firmware bằng PlatformIO, rồi mở `wokwi/diagram.json`.

### Firmware
1. Cài [PlatformIO](https://platformio.org/).
2. Sao chép `firmware/src/secrets.example.h` thành `firmware/src/secrets.h` và điền Wi-Fi + thông tin broker. File này đã được `.gitignore` chặn.
3. Build và nạp:
   ```bash
   cd firmware
   pio run -t upload
   pio device monitor
   ```

### Dashboard
_[cập nhật khi hoàn thành: broker, cổng WebSocket, cách mở]_

---

## Quy trình làm việc

### Thiết lập lần đầu (mỗi thành viên làm một lần)

1. **Đặt tên và email cho Git.** Email phải **trùng với email đã xác minh trên tài khoản GitHub** (GitHub → Settings → Emails). Sai email thì commit không được tính cho bạn.
   ```powershell
   git config --global user.name "Họ Tên Thật"
   git config --global user.email "email-dang-ky-GitHub@..."
   git config --global --list | Select-String "user\."
   ```
2. **Chấp nhận lời mời vào repo** qua email hoặc tại [github.com/notifications](https://github.com/notifications).
3. **Clone repo về máy:**
   ```powershell
   git clone https://github.com/Duytrg7/ce339-N07-pet-feeder.git
   cd ce339-N07-pet-feeder
   ```
4. **Tạo file bí mật:** sao chép `firmware/src/secrets.example.h` thành `firmware/src/secrets.h` rồi điền thông tin. **Không commit file `secrets.h`.**
   ```powershell
   Copy-Item firmware\src\secrets.example.h firmware\src\secrets.h
   ```

### Mỗi lần làm một việc mới

```powershell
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
- **Kiểm tra đóng góp:** `git shortlog -sne --all`. Mỗi người chỉ được có **một dòng**. Một người hiện 2 dòng nghĩa là đã commit bằng tên hoặc email khác, cần đặt lại theo bước 1.

---

## Sử dụng AI

Theo quy định **vùng XANH** của môn học:

| Phần | Công cụ AI | Mức độ | Người kiểm tra |
|---|---|---|---|
| _[ví dụ: khung `MqttService`]_ | _[tên công cụ]_ | _[sinh toàn bộ / gợi ý / sửa lỗi]_ | _[tên SV]_ |

Nhật ký AI chi tiết: [`docs/ai-log.md`](docs/ai-log.md)

---

## Mốc nộp

| Mốc | Thời điểm | Nội dung | Trạng thái |
|---|---|---|---|
| Đăng ký | Tuần 2 | Chọn đề, lập nhóm, phân vai | ✔ |
| Mốc 1 | Tuần 7 | Sơ đồ khối, Wokwi bản đầu, cây topic, bảng chỉ tiêu | ☐ |
| Mốc 2 | Tuần 11 | Cấp Bắt buộc chạy đầu–cuối, số liệu đo | ☐ |
| Mốc 3 | Tuần 14–15 | AI + Mở rộng, báo cáo, slide, video demo | ☐ |