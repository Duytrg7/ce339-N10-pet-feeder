#include "MqttService.h"
#include <time.h>

MqttService *MqttService::instance = nullptr;

MqttService::MqttService()
    : client(net), host(nullptr), port(1883), user(nullptr), pass(nullptr),
      lastReconnectTry(0), cmdPending(false), cfgPending(false), connectedCb(nullptr)
{
    base[0] = '\0';
    pendingCmd = {0, 0.0f};
    pendingCfg = {false, -1, -1, false, -1, -1, false, 0.0f};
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
    client.setKeepAlive(15);   // broker báo offline (LWT) sau ~1,5 × 15 s mất kết nối
    client.setSocketTimeout(5);

    Serial.printf("[MQTT] Base topic: %s\n", base);
}

bool MqttService::connected()
{
    return client.connected();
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
        return;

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
}

/* ─────────────── Publish ─────────────── */

bool MqttService::publishJson(const char *topic, JsonDocument &doc, bool retained)
{
    if (!client.connected())
        return false;

    char buf[512];
    size_t n = serializeJson(doc, buf, sizeof(buf));
    if (n == 0 || n >= sizeof(buf))
    {
        Serial.printf("[MQTT] Payload too large for %s\n", topic);
        return false;
    }
    return client.publish(topic, (const uint8_t *)buf, n, retained);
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
    doc["food"] = foodState;
    doc["feeding"] = feeding;
    doc["rssi"] = WiFi.RSSI();
    return publishJson(tTelemetry, doc);
}

bool MqttService::publishState(const FeederState &s)
{
    JsonDocument doc;
    addTimestamp(doc);
    doc["feeding"] = s.feeding;
    doc["lastFed"] = s.lastFed;
    doc["gramsPerMeal"] = serialized(String(s.gramsPerMeal, 1));
    JsonObject f0 = doc["feed0"].to<JsonObject>();
    f0["h"] = s.h0;
    f0["m"] = s.m0;
    JsonObject f1 = doc["feed1"].to<JsonObject>();
    f1["h"] = s.h1;
    f1["m"] = s.m1;
    return publishJson(tState, doc, true);
}

bool MqttService::publishAck(uint32_t id, const char *status)
{
    JsonDocument doc;
    doc["id"] = id;
    doc["status"] = status;
    doc["uptime_ms"] = millis();
    bool ok = publishJson(tAck, doc);
    Serial.printf("[MQTT] ack id=%lu status=%s\n", (unsigned long)id, status);
    return ok;
}

bool MqttService::publishDispensed(const char *mealId, float targetG, float actualG,
                                   float trayBefore, int h, int m)
{
    JsonDocument doc;
    addTimestamp(doc);
    char hm[6];
    snprintf(hm, sizeof(hm), "%02d:%02d", h, m);
    doc["type"] = "dispensed";
    doc["mealId"] = mealId;
    doc["time"] = hm;
    doc["target_g"] = serialized(String(targetG, 1));
    doc["actual_g"] = serialized(String(actualG, 1));
    doc["trayBefore_g"] = serialized(String(trayBefore, 1));
    return publishJson(tEvent, doc);
}

bool MqttService::publishMealConsumed(const char *mealId, float consumed, float trayAfter, int h, int m)
{
    JsonDocument doc;
    addTimestamp(doc);
    char hm[6];
    snprintf(hm, sizeof(hm), "%02d:%02d", h, m);
    doc["type"] = "meal_consumed";
    doc["mealId"] = mealId;
    doc["time"] = hm;
    doc["consumed_g"] = serialized(String(consumed, 1));
    doc["trayAfter_g"] = serialized(String(trayAfter, 1));
    return publishJson(tEvent, doc);
}

bool MqttService::publishFoodState(const char *where, const char *state)
{
    JsonDocument doc;
    addTimestamp(doc);
    doc["type"] = "food_state";
    doc["where"] = where;
    doc["state"] = state;
    return publishJson(tEvent, doc);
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

        FeederConfig c = {false, -1, -1, false, -1, -1, false, 0.0f};
        if (doc["feed0"].is<JsonObject>())
        {
            c.hasFeed0 = true;
            c.h0 = doc["feed0"]["h"] | -1;
            c.m0 = doc["feed0"]["m"] | -1;
        }
        if (doc["feed1"].is<JsonObject>())
        {
            c.hasFeed1 = true;
            c.h1 = doc["feed1"]["h"] | -1;
            c.m1 = doc["feed1"]["m"] | -1;
        }
        if (!doc["gramsPerMeal"].isNull())
        {
            c.hasGrams = true;
            c.gramsPerMeal = doc["gramsPerMeal"] | 0.0f;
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
