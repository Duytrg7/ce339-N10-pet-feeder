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

Tiền tố bắt buộc: `ce339/N07/`

| Topic | Hướng | Retained | Nội dung |
|---|---|---|---|
| `ce339/N07/feeder/01/telemetry` | ESP → | – | `{"ts":..., "hopper_g":..., "tray_g":..., "food":..., "feeding":...}` mỗi 10 s |
| `ce339/N07/feeder/01/state` | ESP → | ✔ | Trạng thái: đang xả, lịch hiện tại, gram/bữa |
| `ce339/N07/feeder/01/status` | ESP → | ✔ | `online` / `offline` (LWT) |
| `ce339/N07/feeder/01/event` | ESP → | – | Nhật ký: `dispensed`, `meal_consumed`, `food_state` |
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
- Kết nối `broker.hivemq.com`, rồi subscribe `ce339/N07/feeder/01/#`.
- Sau khoảng 10 s phải thấy `telemetry`, ngoài ra có `status` = `online` và `state`.
- Gửi lệnh thử: publish vào `ce339/N07/feeder/01/cmd` nội dung `{"id":1,"action":"feed","grams":20}`, sau đó phải thấy các bản tin `ack`.

### Dashboard
_[cập nhật khi hoàn thành: broker, cổng WebSocket, cách mở]_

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
   git clone https://github.com/Duytrg7/ce339-N07-pet-feeder.git
   cd ce339-N07-pet-feeder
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

Nhật ký AI chi tiết: [`docs/ai-log.md`](docs/ai-log.md)

---

## Mốc nộp

| Mốc | Thời điểm | Nội dung | Trạng thái |
|---|---|---|---|
| Đăng ký | Tuần 2 | Chọn đề, lập nhóm, phân vai | ✔ |
| Mốc 1 | Tuần 7 | Sơ đồ khối, Wokwi bản đầu, cây topic, bảng chỉ tiêu | ☐ |
| Mốc 2 | Tuần 11 | Cấp Bắt buộc chạy đầu–cuối, số liệu đo | ☐ |
| Mốc 3 | Tuần 14–15 | AI + Mở rộng, báo cáo, slide, video demo | ☐ |
