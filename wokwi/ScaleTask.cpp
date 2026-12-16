// Bản cho wokwi.com: bật chế độ mô phỏng (Wi-Fi Wokwi-GUEST, không RTC, hệ số cân Wokwi, giả lập khối lượng)
#define WOKWI_SIM

#include "ScaleTask.h"

void ScaleTask::begin(WeightSensor *h, WeightSensor *t, Feeder *f)
{
    hopper = h;
    tray = t;
    feeder = f;
    simLastTick = millis();

#ifdef WOKWI_SIM
    simUpdate(); // áp tồn kho ảo ngay từ đầu
#endif

    // Core 1 (cùng loop), ưu tiên 1: để core 0 riêng cho Wi-Fi.
    // Thư viện HX711 tự khoá ngắt trong lúc đọc từng bit nên không lo bị chen ngang.
    xTaskCreatePinnedToCore(runThunk, "scale", 4096, this, 1, nullptr, 1);
    Serial.println("[SCALE] Task đọc cân đã chạy (core 0)");
}

void ScaleTask::runThunk(void *arg)
{
    static_cast<ScaleTask *>(arg)->run();
}

ScaleReading ScaleTask::get()
{
    ScaleReading r;
    taskENTER_CRITICAL(&mux);
    r = shared;
    taskEXIT_CRITICAL(&mux);
    return r;
}

void ScaleTask::setFeeding(bool f) { feeding = f; }
void ScaleTask::requestTare(uint8_t which) { tareReq = which; }
void ScaleTask::requestRaw() { rawReq = true; }

void ScaleTask::run()
{
    for (;;)
    {
#ifdef WOKWI_SIM
        simUpdate();
#endif
        // ── Yêu cầu từ loop ──
        uint8_t t = tareReq;
        if (t)
        {
            tareReq = 0;
            if (t & 1)
                hopper->tare(20);
            if (t & 2)
                tray->tare(20);
            lastSlow = 0; // đo lại ngay
        }
        if (rawReq)
        {
            rawReq = false;
            Serial.printf("[RAW] Hopper: %ld | Tray: %ld\n",
                          hopper->getRawAverage(10), tray->getRawAverage(10));
        }

        if (feeding)
        {
            // ── Đang xả: đọc nhanh cân hộp, mỗi mẫu mới (HX711 ~10 mẫu/s) ──
            if (hopper->isReady())
            {
                float w = hopper->measureFastFiltered(40.0f);
                taskENTER_CRITICAL(&mux);
                shared.hopperG = w;
                shared.updatedAt = millis();
                taskEXIT_CRITICAL(&mux);
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        // ── Bình thường: đo cả 2 cân mỗi SLOW_PERIOD_MS ──
        uint32_t now = millis();
        if (lastSlow == 0 || now - lastSlow >= SLOW_PERIOD_MS)
        {
            lastSlow = now;
            float h = hopper->measure(); // trung vị 5 mẫu + EMA
            float tr = tray->measure();
            FoodState fs = hopper->getFoodState();

            taskENTER_CRITICAL(&mux);
            shared.hopperG = h;
            shared.trayG = tr;
            shared.hopperState = fs;
            shared.updatedAt = millis();
            shared.seq++;
            taskEXIT_CRITICAL(&mux);

            Serial.printf("[SCALE] Hopper: %.1fg | Tray: %.1fg\n", h, tr);
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* ─────────────── Giả lập khối lượng (WOKWI_SIM) ─────────────── */

float ScaleTask::simOut()
{
    return SIM_FLOW_G_PER_MS * (float)feeder->gateOpenTotalMs();
}

void ScaleTask::simUpdate()
{
    uint32_t now = millis();
    uint32_t dt = now - simLastTick;
    simLastTick = now;

    // Thú ăn dần sau khi xả xong
    if (simEatLeft > 0.0f && now >= simEatAt)
    {
        float e = SIM_EAT_RATE_G_PER_MS * dt;
        if (e > simEatLeft)
            e = simEatLeft;
        simEaten = simEaten + e;
        simEatLeft = simEatLeft - e;
    }

    float out = simOut();
    float hopperVirtual = simStock - (out - simStockBase);
    float trayVirtual = (out - simEaten) - simTrayBase;
    hopper->setSimOffset(hopperVirtual);
    tray->setSimOffset(trayVirtual);
}

void ScaleTask::simServed(float grams)
{
#ifdef WOKWI_SIM
    if (grams <= 0.0f)
        return;
    simEatLeft = simEatLeft + grams * simAppetite;
    simEatAt = millis() + SIM_EAT_DELAY_MS;
    Serial.printf("[SIM] Thú sẽ ăn %.1fg (%.0f%% của %.1fg) sau %lu s\n",
                  grams * simAppetite, simAppetite * 100.0f, grams,
                  (unsigned long)(SIM_EAT_DELAY_MS / 1000));
#else
    (void)grams;
#endif
}

void ScaleTask::simSetStock(float grams)
{
    simStockBase = simOut();
    simStock = grams;
    Serial.printf("[SIM] Tồn kho hộp ảo = %.0fg\n", grams);
}

void ScaleTask::simSetAppetite(float pct)
{
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    simAppetite = pct / 100.0f;
    Serial.printf("[SIM] Thú sẽ ăn %.0f%% khẩu phần ở các bữa sau\n", pct);
}

void ScaleTask::simCleanTray()
{
    simEatLeft = 0.0f;
    simTrayBase = simOut() - simEaten;
    Serial.println("[SIM] Đã dọn khay (thức ăn ảo trên khay = 0)");
}

void ScaleTask::simPrint()
{
    float out = simOut();
    Serial.printf("[SIM] Đã xả tổng %.1fg | hộp ảo %.1fg | khay ảo %.1fg | còn ăn %.1fg | khẩu vị %.0f%%\n",
                  out, simStock - (out - simStockBase), (out - simEaten) - simTrayBase,
                  simEatLeft, simAppetite * 100.0f);
}
