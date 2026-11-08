#ifndef MQTT_SERVICE_H
#define MQTT_SERVICE_H

#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

/*
   MqttService
   ------------------------------------------------------------
   Toàn bộ giao tiếp MQTT của máy cho ăn.
   Topic gốc: ce339/<group>/feeder/<deviceId>/

     telemetry  ESP → (10 s/lần)      khối lượng hộp, khay, trạng thái
     state      ESP → (retained)      đang xả, bữa gần nhất, lịch, gram/bữa
     status     ESP → (retained, LWT) "online" / "offline"
     event      ESP →                 dispensed, meal_consumed, food_state
     ack        ESP →                 phản hồi lệnh cmd (kèm id để đo độ trễ)
     cmd        → ESP                 {"id":17,"action":"feed","grams":20}
     config     → ESP (retained)      {"feed0":{"h":7,"m":30},"feed1":{...},"gramsPerMeal":25}

   Lệnh và cấu hình nhận trong callback chỉ được LƯU LẠI;
   main.cpp lấy ra bằng takeFeedCommand() / takeConfig() và xử lý trong loop().
*/

struct FeedCommand
{
    uint32_t id;
    float grams;
};

struct FeederConfig
{
    bool hasFeed0;
    int h0, m0;
    bool hasFeed1;
    int h1, m1;
    bool hasGrams;
    float gramsPerMeal;
};

struct FeederState
{
    bool feeding;
    const char *lastFed; // "HH:MM" hoặc "" nếu chưa có
    float gramsPerMeal;
    int h0, m0, h1, m1; // -1 nếu chưa đặt
};

class MqttService
{
public:
    MqttService();

    void begin(const char *host, uint16_t port,
               const char *user, const char *pass,
               const char *group, const char *deviceId);

    // Gọi liên tục trong loop(): tự kết nối lại (không chặn quá lâu) + xử lý gói tin
    void loop();
    bool connected();

    bool publishTelemetry(float hopperG, float trayG, const char *foodState, bool feeding);
    bool publishState(const FeederState &s);
    bool publishAck(uint32_t id, const char *status);
    bool publishDispensed(const char *mealId, float targetG, float actualG, float trayBefore, int h, int m);
    bool publishMealConsumed(const char *mealId, float consumed, float trayAfter, int h, int m);
    bool publishFoodState(const char *where, const char *state);

    // Trả true nếu có lệnh/cấu hình mới (mỗi lệnh chỉ lấy ra 1 lần)
    bool takeFeedCommand(FeedCommand &out);
    bool takeConfig(FeederConfig &out);

    // Callback khi vừa kết nối (lại) thành công — main dùng để gửi lại state
    void onConnected(void (*cb)()) { connectedCb = cb; }

private:
    WiFiClient net;
    PubSubClient client;

    const char *host;
    uint16_t port;
    const char *user;
    const char *pass;

    char base[64];
    char tTelemetry[80], tState[80], tStatus[80], tEvent[80], tAck[80], tCmd[80], tConfig[80];
    char clientId[48];

    unsigned long lastReconnectTry;
    static const unsigned long RECONNECT_INTERVAL = 5000;

    bool cmdPending;
    FeedCommand pendingCmd;
    bool cfgPending;
    FeederConfig pendingCfg;

    void (*connectedCb)();

    bool reconnect();
    bool publishJson(const char *topic, JsonDocument &doc, bool retained = false);
    void handleMessage(char *topic, byte *payload, unsigned int length);
    static void staticCallback(char *topic, byte *payload, unsigned int length);
    static MqttService *instance;
};

#endif
