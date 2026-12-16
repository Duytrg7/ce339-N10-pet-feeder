#ifndef SCALE_TASK_H
#define SCALE_TASK_H

#include <Arduino.h>
#include "WeightSensor.h"
#include "Feeder.h"

/*
   ScaleTask
   ------------------------------------------------------------
   Task FreeRTOS riêng (core 0) sở hữu 2 HX711. loop() chỉ đọc bản sao kết quả
   → loop không bao giờ bị chặn ~1 s vì đọc cân, lệnh MQTT được xử lý ngay.

   Hai chế độ:
     - Thường  : mỗi SLOW_PERIOD_MS đo cả 2 cân bằng measure() (trung vị + EMA)
     - Đang xả : chỉ đọc cân hộp, từng mẫu (measureFastFiltered) để Feeder
                 đóng cửa đúng lúc đủ gram

   Giả lập khối lượng (chỉ bản WOKWI_SIM):
     Wokwi không tự đổi khối lượng khi servo mở, nên task cộng một khối lượng ảo:
       hộp  = tồn kho ảo − lưu lượng × thời gian cửa mở
       khay = lượng đã rơi xuống − lượng thú đã ăn
     Thú "ăn" với tốc độ SIM_EAT_RATE, ăn SIM_APPETITE % khẩu phần (đổi bằng lệnh eat).
*/

struct ScaleReading
{
    float hopperG;
    float trayG;
    FoodState hopperState;
    uint32_t updatedAt; // millis() lúc cập nhật
    uint32_t seq;       // tăng mỗi lần đo thường xong (cả 2 cân)
};

class ScaleTask
{
public:
    static const uint32_t SLOW_PERIOD_MS = 3000;

    void begin(WeightSensor *hopper, WeightSensor *tray, Feeder *feeder);

    ScaleReading get();
    void setFeeding(bool feeding); // loop báo đang xả → chuyển chế độ đọc nhanh

    // Yêu cầu từ loop (thực hiện trong task, vì chỉ task được chạm HX711)
    void requestTare(uint8_t which); // 1 = hộp, 2 = khay, 3 = cả hai
    void requestRaw();

    // ── Giả lập (WOKWI_SIM) ──
    void simServed(float grams);  // báo vừa xả xong → thú bắt đầu ăn
    void simSetStock(float grams);
    void simSetAppetite(float pct);
    void simCleanTray();
    void simPrint();

private:
    WeightSensor *hopper = nullptr;
    WeightSensor *tray = nullptr;
    Feeder *feeder = nullptr;

    portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    ScaleReading shared = {0, 0, FOOD_UNKNOWN, 0, 0};
    volatile bool feeding = false;
    volatile uint8_t tareReq = 0;
    volatile bool rawReq = false;
    uint32_t lastSlow = 0;

    // Giả lập
    static constexpr float SIM_FLOW_G_PER_MS = 0.03f; // 30 g/s khi cửa mở (chọn qua thử: sai số xả ~2%)
    static constexpr float SIM_EAT_RATE_G_PER_MS = 0.002f; // 2 g/s
    static const uint32_t SIM_EAT_DELAY_MS = 5000; // thú tới ăn sau 5 s
    volatile float simStock = 1000.0f;   // tồn kho ảo lúc nạp (g)
    volatile float simStockBase = 0.0f;  // lượng đã xả (g) tại lần nạp gần nhất
    volatile float simTrayBase = 0.0f;   // lượng đã xả − đã ăn tại lần dọn khay
    volatile float simEaten = 0.0f;
    volatile float simEatLeft = 0.0f;
    volatile float simAppetite = 0.9f;
    volatile uint32_t simEatAt = 0;
    uint32_t simLastTick = 0;

    static void runThunk(void *arg);
    void run();
    void simUpdate();
    float simOut(); // tổng gram đã rơi khỏi hộp từ lúc khởi động
};

#endif
