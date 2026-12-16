// Bản cho wokwi.com: bật chế độ mô phỏng (Wi-Fi Wokwi-GUEST, không RTC, hệ số cân Wokwi, giả lập khối lượng)
#define WOKWI_SIM

#include "MqttService.h"
#include <time.h>

MqttService *MqttService::instance = nullptr;

MqttService::MqttService()
    : client(net), host(nullptr), port(1883), user(nullptr), pass(nullptr),
      lastReconnectTry(0), cmdPending(false), cfgPending(false), connectedCb(nullptr),
      qHead(0), qCount(0), qDropped(0), qFlushed(0)
{
    base[0] = '\0';
    pendingCmd = {0, 0.0f};
    pendingCfg = {};
}

void MqttService::begin(const char *h, uint16_t p,
                        const char *u, const char *pw,
                        const char *group, const char *deviceId)
{
    host = h;
    port = p;
    user = u;
    pass = pw;
    instance = this;

    snprintf(base, sizeof(base), "ce339/%s/feeder/%s", group, deviceId);
    snprintf(tTelemetry, sizeof(tTelemetry), "%s/telemetry", base);
    snprintf(tState, sizeof(tState), "%s/state", base);
    snprintf(tStatus, sizeof(tStatus), "%s/status", base);
    snprintf(tEvent, sizeof(tEvent), "%s/event", base);
    snprintf(tAck, sizeof(tAck), "%s/ack", base);
    snprintf(tCmd, sizeof(tCmd), "%s/cmd", base);
    snprintf(tConfig, sizeof(tConfig), "%s/config", base);

    // Client ID phải duy nhất trên broker công cộng → thêm 4 hex cuối của MAC
    uint64_t mac = ESP.getEfuseMac();
    snprintf(clientId, sizeof(clientId), "ce339-%s-feeder-%s-%04X",
             group, deviceId, (unsigned)(mac & 0xFFFF));

    client.setServer(host, port);
    client.setCallback(staticCallback);
    client.setBufferSize(512); // mặc định 256 byte, không đủ cho JSON state
#ifdef WOKWI_SIM
    // Wokwi chạy chậm hơn thời gian thực (~55–60%): keep-alive 15 s dễ bị broker
    // tính quá hạn theo đồng hồ thật → tăng lên 30 s cho bản mô phỏng.
    client.setKeepAlive(30);
#else
    client.setKeepAlive(15);   // broker báo offline (LWT) sau ~1,5 × 15 s mất kết nối
#endif
    client.setSocketTimeout(5);

    Serial.printf("[MQTT] Base topic: %s\n", base);
}

bool MqttService::connected()
{
    // Khi Wi-Fi rớt, client.connected() có thể vẫn báo true một lúc (socket chưa
    // kịp phát hiện) → kiểm tra cả Wi-Fi để không gửi vào một kết nối đã chết.
    return WiFi.status() == WL_CONNECTED && client.connected();
}

bool MqttService::reconnect()
{
    Serial.printf("[MQTT] Connecting to %s:%u as %s ...\n", host, port, clientId);

    const char *u = (user && user[0]) ? user : nullptr;
    const char *p = (pass && pass[0]) ? pass : nullptr;

    // LWT: nếu ESP mất kết nối đột ngột, broker tự publish "offline" (retained)
    bool ok = client.connect(clientId, u, p, tStatus, 1, true, "offline");
    if (!ok)
    {
        Serial.printf("[MQTT] Connect failed, rc=%d\n", client.state());
        return false;
    }

    Serial.println("[MQTT] Connected");
    client.publish(tStatus, "online", true);
    client.subscribe(tCmd, 1);
    client.subscribe(tConfig, 1); // retained → nhận ngay cấu hình gần nhất

    if (connectedCb)
        connectedCb();
    return true;
}

void MqttService::loop()
{
    if (WiFi.status() != WL_CONNECTED)
    {
        // Wi-Fi rớt: đóng socket cũ ngay (không gửi DISCONNECT, để broker vẫn
        // phát LWT "offline"); lúc có Wi-Fi lại sẽ kết nối MQTT mới từ đầu.
        if (net.connected())
        {
            net.stop();
            Serial.println("[MQTT] Wi-Fi lost → offline, telemetry/event sẽ được xếp hàng");
        }
        return;
    }

    if (!client.connected())
    {
        unsigned long now = millis();
        if (lastReconnectTry == 0 || now - lastReconnectTry >= RECONNECT_INTERVAL)
        {
            lastReconnectTry = now;
            reconnect();
        }
        return;
    }

    client.loop();
    flushQueue();
}

/* ─────────────── Hàng đợi gửi bù ─────────────── */

const char *MqttService::queueTopicName(uint8_t topic)
{
    return topic == Q_EVENT ? tEvent : tTelemetry;
}

void MqttService::enqueue(QueueTopic topic, const char *payload, size_t len)
{
    if (len >= QUEUE_MSG_MAX)
    {
        Serial.printf("[QUEUE] Payload %u byte quá lớn, bỏ qua\n", (unsigned)len);
        qDropped++;
        return;
    }

    if (qCount == QUEUE_CAPACITY)
    {
        // Đầy → bỏ bản tin CŨ NHẤT để giữ dữ liệu mới nhất
        qHead = (qHead + 1) % QUEUE_CAPACITY;
        qCount--;
        qDropped++;
    }

    uint16_t tail = (qHead + qCount) % QUEUE_CAPACITY;
    queue[tail].topic = topic;
    queue[tail].len = (uint16_t)len;
    memcpy(queue[tail].payload, payload, len);
    qCount++;

    Serial.printf("[QUEUE] +1 %s | đang chờ %u, đã bỏ %lu\n",
                  topic == Q_EVENT ? "event" : "telemetry",
                  qCount, (unsigned long)qDropped);
}

void MqttService::flushQueue()
{
    if (qCount == 0 || !connected())
        return;

    // Gửi từng ít một để không chặn loop() và không dồn broker
    for (uint8_t i = 0; i < FLUSH_PER_LOOP && qCount > 0; i++)
    {
        QueuedMsg &m = queue[qHead];
        if (!client.publish(queueTopicName(m.topic), (const uint8_t *)m.payload, m.len, false))
            return; // gửi lỗi → giữ lại, thử ở vòng sau

        qHead = (qHead + 1) % QUEUE_CAPACITY;
        qCount--;
        qFlushed++;
    }

    if (qCount == 0)
    {
        Serial.printf("[QUEUE] Đã gửi bù xong %lu bản tin (tổng bị bỏ: %lu)\n",
                      (unsigned long)qFlushed, (unsigned long)qDropped);
        qFlushed = 0;
    }
}

/* ─────────────── Publish ─────────────── */

bool MqttService::publishJson(const char *topic, JsonDocument &doc, bool retained,
                              bool queueable, QueueTopic qTopic)
{
    bool online = connected();

    if (!online && !queueable)
        return false; // ack/state: mất kết nối thì bỏ

    // Xếp hàng khi: đang mất kết nối, HOẶC còn bản tin cũ chưa gửi bù
    // (để bản tin mới không chen lên trước bản tin cũ)
    bool toQueue = queueable && (!online || qCount > 0);
    if (toQueue && !online)
        doc["queued"] = true; // đánh dấu dữ liệu được gửi muộn

    char buf[512];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    if (n == 0 || n >= sizeof(buf))
    {
        Serial.printf("[MQTT] Payload too large for %s\n", topic);
        return false;
    }

    if (toQueue)
    {
        enqueue(qTopic, buf, n);
        return true; // đã nhận, sẽ gửi sau
    }

    if (client.publish(topic, (const uint8_t *)buf, n, retained))
        return true;

    // Gửi trực tiếp thất bại (kết nối vừa đứt) → vẫn giữ lại để gửi bù
    if (queueable)
    {
        enqueue(qTopic, buf, n);
        return true;
    }
    return false;
}

static void addTimestamp(JsonDocument &doc)
{
    time_t t = time(nullptr);
    doc["ts"] = (t > 1700000000) ? (long)t : 0; // 0 = chưa đồng bộ NTP
    doc["uptime_ms"] = millis();
}

bool MqttService::publishTelemetry(float hopperG, float trayG, const char *foodState, bool feeding)
{
    JsonDocument doc;
    addTimestamp(doc);
    doc["hopper_g"] = serialized(String(hopperG, 1));
    doc["tray_g"] = serialized(String(trayG, 1));
    doc["food_state"] = foodState;
    doc["feeding"] = feeding;
    doc["rssi"] = WiFi.RSSI();
    return publishJson(tTelemetry, doc, false, true, Q_TELEMETRY);
}

bool MqttService::publishState(const FeederState &s)
{
    JsonDocument doc;
    addTimestamp(doc);
    doc["feeding"] = s.feeding;
    doc["food_state"] = s.foodState;
    doc["low_food"] = s.lowFood;
    doc["grams_per_meal"] = serialized(String(s.gramsPerMeal, 1));
    JsonArray sch = doc["schedule"].to<JsonArray>();
    if (s.h0 >= 0 && s.m0 >= 0)
    {
        JsonObject f = sch.add<JsonObject>();
        f["h"] = s.h0;
        f["m"] = s.m0;
    }
    if (s.h1 >= 0 && s.m1 >= 0)
    {
        JsonObject f = sch.add<JsonObject>();
        f["h"] = s.h1;
        f["m"] = s.m1;
    }
    doc["last_fed"] = s.lastFed;
    doc["low_food_g"] = serialized(String(s.lowFoodG, 1));
    doc["low_food_hyst_g"] = serialized(String(s.lowFoodHystG, 1));
    return publishJson(tState, doc, true);
}

bool MqttService::publishAck(uint32_t id, const char *result, float dispensedG)
{
    JsonDocument doc;
    doc["id"] = id;
    doc["result"] = result;
    if (dispensedG >= 0.0f)
        doc["dispensed_g"] = serialized(String(dispensedG, 1));
    doc["uptime_ms"] = millis();
    bool ok = publishJson(tAck, doc);
    Serial.printf("[MQTT] ack id=%lu result=%s%s\n", (unsigned long)id, result,
                  ok ? "" : " (KHÔNG gửi được: mất kết nối)");
    return ok;
}

static void addHM(JsonDocument &doc, int h, int m)
{
    char hm[6];
    snprintf(hm, sizeof(hm), "%02d:%02d", h, m);
    doc["time"] = hm;
}

bool MqttService::publishFeed(const char *mealId, const char *source, float targetG, float dispensedG,
                              float trayBeforeG, int h, int m)
{
    JsonDocument doc;
    addTimestamp(doc);
    doc["type"] = "feed";
    doc["meal_id"] = mealId;
    doc["source"] = source;
    addHM(doc, h, m);
    doc["target_g"] = serialized(String(targetG, 1));
    doc["dispensed_g"] = serialized(String(dispensedG, 1));
    doc["tray_before_g"] = serialized(String(trayBeforeG, 1));
    return publishJson(tEvent, doc, false, true, Q_EVENT);
}

bool MqttService::publishMealConsumed(const char *mealId, float consumedG, float trayAfterG, int h, int m)
{
    JsonDocument doc;
    addTimestamp(doc);
    doc["type"] = "meal_consumed";
    doc["meal_id"] = mealId;
    addHM(doc, h, m);
    doc["consumed_g"] = serialized(String(consumedG, 1));
    doc["tray_after_g"] = serialized(String(trayAfterG, 1));
    return publishJson(tEvent, doc, false, true, Q_EVENT);
}

bool MqttService::publishLowFood(bool active, float hopperG, float lowThresholdG)
{
    JsonDocument doc;
    addTimestamp(doc);
    doc["type"] = "low_food";
    doc["active"] = active;
    doc["hopper_g"] = serialized(String(hopperG, 1));
    doc["threshold_g"] = serialized(String(lowThresholdG, 1));
    return publishJson(tEvent, doc, false, true, Q_EVENT);
}

bool MqttService::publishAnomaly(const char *mealId, float consumedG, float z, float threshold,
                                 float meanG, float stdG, uint8_t samples)
{
    JsonDocument doc;
    addTimestamp(doc);
    doc["type"] = "anomaly";
    doc["meal_id"] = mealId;
    doc["consumed_g"] = serialized(String(consumedG, 1));
    doc["z"] = serialized(String(z, 2));
    doc["threshold"] = serialized(String(threshold, 2));
    doc["mean_g"] = serialized(String(meanG, 1));
    doc["std_g"] = serialized(String(stdG, 1));
    doc["samples"] = samples;
    return publishJson(tEvent, doc, false, true, Q_EVENT);
}

/* ─────────────── Nhận lệnh / cấu hình ─────────────── */

void MqttService::staticCallback(char *topic, byte *payload, unsigned int length)
{
    if (instance)
        instance->handleMessage(topic, payload, length);
}

void MqttService::handleMessage(char *topic, byte *payload, unsigned int length)
{
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, (const char *)payload, length); // const → ArduinoJson copy chuỗi, an toàn khi publish trong callback

    if (strcmp(topic, tCmd) == 0)
    {
        uint32_t id = doc["id"] | 0;
        if (err)
        {
            Serial.printf("[MQTT] Bad cmd JSON: %s\n", err.c_str());
            publishAck(id, "error_bad_json");
            return;
        }

        const char *action = doc["action"] | "";
        if (strcmp(action, "feed") != 0)
        {
            publishAck(id, "error_unknown_action");
            return;
        }

        if (cmdPending)
        {
            // Lệnh trước chưa kịp xử lý → từ chối lệnh mới thay vì ghi đè
            publishAck(id, "error_busy");
            return;
        }

        pendingCmd.id = id;
        pendingCmd.grams = doc["grams"] | -1.0f;
        cmdPending = true;
        Serial.printf("[MQTT] cmd feed id=%lu grams=%.1f\n", (unsigned long)id, pendingCmd.grams);
    }
    else if (strcmp(topic, tConfig) == 0)
    {
        if (length == 0)
            return; // retained bị xoá
        if (err)
        {
            Serial.printf("[MQTT] Bad config JSON: %s\n", err.c_str());
            return;
        }

        FeederConfig c = {};

        // schedule: mảng [{"h":7,"m":0}, ...] (hợp đồng) hoặc feed0/feed1 (kiểu cũ)
        if (doc["schedule"].is<JsonArray>())
        {
            c.hasSchedule = true;
            for (JsonObject f : doc["schedule"].as<JsonArray>())
            {
                if (c.feedCount >= CONFIG_MAX_FEEDS)
                    break;
                c.h[c.feedCount] = f["h"] | -1;
                c.m[c.feedCount] = f["m"] | -1;
                c.feedCount++;
            }
        }
        else if (doc["feed0"].is<JsonObject>() || doc["feed1"].is<JsonObject>())
        {
            c.hasSchedule = true;
            c.feedCount = 2;
            c.h[0] = doc["feed0"]["h"] | -1;
            c.m[0] = doc["feed0"]["m"] | -1;
            c.h[1] = doc["feed1"]["h"] | -1;
            c.m[1] = doc["feed1"]["m"] | -1;
        }

        JsonVariant g = doc["grams_per_meal"].isNull() ? doc["gramsPerMeal"] : doc["grams_per_meal"];
        if (!g.isNull())
        {
            c.hasGrams = true;
            c.gramsPerMeal = g | 0.0f;
        }
        if (!doc["low_food_g"].isNull())
        {
            c.hasLowFood = true;
            c.lowFoodG = doc["low_food_g"] | 0.0f;
        }
        if (!doc["low_food_hyst_g"].isNull())
        {
            c.hasLowFoodHyst = true;
            c.lowFoodHystG = doc["low_food_hyst_g"] | 0.0f;
        }

        pendingCfg = c;
        cfgPending = true;
        Serial.println("[MQTT] config received");
    }
}

bool MqttService::takeFeedCommand(FeedCommand &out)
{
    if (!cmdPending)
        return false;
    out = pendingCmd;
    cmdPending = false;
    return true;
}

bool MqttService::takeConfig(FeederConfig &out)
{
    if (!cfgPending)
        return false;
    out = pendingCfg;
    cfgPending = false;
    return true;
}
