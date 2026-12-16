# Tiến độ dự án – CE339 Nhóm N10

> Cập nhật lần cuối: **08/11/2026**. Mỗi khi hoàn thành một mục, người phụ trách đánh dấu ✅ và ghi ngày, trong cùng Pull Request với phần code.

## Tổng quan

| Mốc | Thời điểm | Trạng thái |
|---|---|---|
| Đăng ký đề tài | Tuần 2 | ☐ Chờ GV duyệt (đề tự đề xuất, nhóm 4 SV, mã N10) |
| **Mốc 1** – Thiết kế, Wokwi, cây topic, ESP32 gửi được dữ liệu | Tuần 7 | 🟡 Phần thiết bị–MQTT đã chạy; còn báo cáo 4–6 trang |
| **Mốc 2** – Cấp Bắt buộc chạy đầu–cuối, có số liệu đo | Tuần 11 | ☐ |
| **Mốc 3** – AI + Mở rộng, báo cáo cuối, video | Tuần 14–15 | ☐ |

---

## Mốc 1

| Hạng mục | Trạng thái | Minh chứng |
|---|---|---|
| Sơ đồ khối | ✅ | [`docs/design.md` §1](design.md#1-sơ-đồ-khối) |
| Sơ đồ nối dây Wokwi | ✅ | [`firmware/diagram.json`](../firmware/diagram.json), [`wokwi/`](../wokwi/) |
| Cây topic MQTT + payload | ✅ | [`docs/design.md` §3](design.md#3-cây-topic-mqtt) |
| Luồng giám sát / điều khiển | ✅ | [`docs/design.md` §4–5](design.md#4-luồng-giám-sát) |
| Bảng chỉ tiêu | ✅ | [`docs/design.md` §6](design.md#6-bảng-chỉ-tiêu) |
| ESP32 đọc được cảm biến | ✅ | Thử nghiệm C2 |
| ESP32 gửi dữ liệu lên MQTT | ✅ | Thử nghiệm C1–C5 |
| Báo cáo ngắn 4–6 trang | ☐ | |

### Kết quả thử nghiệm MQTT trên Wokwi (08/11/2026)

| # | Thử nghiệm | Kết quả | Ảnh |
|---|---|---|---|
| C1 | Telemetry định kỳ 10 s; `status` online; `state` | ✅ Chu kỳ theo `uptime_ms` đúng 10 s | [c1](image/SV2/c1-telemetry.png) |
| C2 | Kéo load cell hopper lên 1 kg | ✅ `hopper_g` = 1000.0, event `food_state` PRESENT | [c2](image/SV2/c2-load.png) |
| C3 | Lệnh `cmd` feed 20 g | ✅ `ack` accepted sau ~1 s → feeding → done; lệnh thứ 2 lúc đang xả → `error_busy` | [c3](image/SV2/c3-cmd-ack.png) |
| C4 | Dừng mô phỏng | ✅ `status` = offline (LWT) | [c4](image/SV2/c4-offline.png) |
| C5 | `config` retained + khởi động lại | ✅ `state` cập nhật ngay; sau khởi động lại giữ cấu hình (NVS + retained) | [c5](image/SV2/c5-config.png) |
| C6 | Mất mạng (`net_off`) → gửi bù (`net_on`) | ✅ net_off ~50 s → net_on: gửi bù 5/5, bỏ 0, đúng thứ tự, có queued:true | [c6](image/SV2/c6-offline-buffer.png) |

**Hạn chế đã ghi nhận:**
- Wokwi chạy khoảng 55–60% tốc độ thực. Số đo theo đồng hồ thật (độ trễ) phải ghi kèm % tốc độ mô phỏng.
- Load cell Wokwi không tự giảm khi servo mở, nên lần xả theo gram hết thời gian chờ (`actual_g` = 0). Sẽ xử lý bằng chế độ giả lập khối lượng ở Mốc 2.
- Lúc khởi động, HX711 chưa sẵn sàng nên bỏ qua tare. Trên Wokwi không ảnh hưởng; trên phần cứng thật cần sửa.

---

## Việc theo thành viên

### SV1 – Firmware · _[tên]_
- [ ] Tạo dự án wokwi.com, lấy link nộp bài
- [ ] Lọc trung vị/EMA cho số đo cân
- [ ] Chế độ giả lập khối lượng trên Wokwi (servo mở → hộp giảm, khay tăng)
- [ ] Tách `loop()` thành task FreeRTOS
- [ ] Sửa tare lúc khởi động (chờ HX711 sẵn sàng)

### SV2 – MQTT · Trương Sĩ Duy
- [x] Cây topic, telemetry JSON 10 s
- [x] `cmd` / `ack`, từ chối lệnh khi đang bận
- [x] LWT + retained (`status`, `state`, `config`)
- [x] `config` qua topic + lưu NVS
- [x] Gửi bù khi mất Wi-Fi: ✅, gửi bù 5, bị bỏ 0
- [ ] Đo chu kỳ gửi ≥ 100 mẫu, xuất CSV vào `data/`

### SV3 – Dashboard + Backend · _[tên]_
- [ ] Dashboard MQTT.js qua WebSocket: biểu đồ, nút cho ăn (`cmd` có `id`), form lịch (`config`)
- [ ] Hiển thị bản tin gửi bù (`"queued": true`) theo `ts`
- [ ] Backend TH4: subscribe `ce339/N10/feeder/01/#` → SQLite → xuất CSV
- [ ] Đăng dashboard lên GitHub Pages

### SV4 – AI + Đo đạc · _[tên]_
- [ ] Script đo độ trễ `cmd` → `ack` (20 lần), xuất CSV
- [ ] Kiểm tra cảnh báo hết thức ăn không báo lặp
- [ ] z-score trượt phát hiện bỏ ăn trên ESP32
- [ ] Báo cáo, slide, `docs/ai-log.md`
