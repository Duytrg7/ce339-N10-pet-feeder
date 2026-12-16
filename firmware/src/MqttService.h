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

   Định dạng payload theo hợp đồng chung của nhóm: docs/mqtt-payload.md

     telemetry  ESP → (10 s/lần)      hopper_g, tray_g, food_state, feeding
     state      ESP → (retained)      feeding, food_state, low_food, grams_per_meal, schedule[]
     status     ESP → (retained, LWT) "online" / "offline"
     event      ESP →                 feed, meal_consumed, low_food, anomaly
     ack        ESP →                 {"id":17,"result":"accepted"} ... {"result":"done","dispensed_g":19.6}
     cmd        → ESP                 {"id":17,"action":"feed","grams":20}
     config     → ESP (retained)      {"grams_per_meal":25,"schedule":[{"h":7,"m":0}],"low_food_g":100,"low_food_hyst_g":20}

   Lệnh và cấu hình nhận trong callback chỉ được LƯU LẠI;
   main.cpp lấy ra bằng takeFeedCommand() / takeConfig() và xử lý trong loop().

   GỬI BÙ KHI MẤT KẾT NỐI
   telemetry và event được đưa vào hàng đợi vòng (ring buffer) trong RAM khi
   chưa kết nối broker; có kết nối lại thì gửi dần theo đúng thứ tự cũ.
   Bản tin gửi bù giữ nguyên ts/uptime_ms lúc tạo và có thêm "queued":true.
   ack và state KHÔNG xếp hàng: ack quá hạn vô nghĩa, state là retained
   và luôn được gửi lại ngay khi kết nối lại.
*/

#define QUEUE_MSG_MAX 256 // payload telemetry/event dài nhất ~200 byte

struct FeedCommand
{
    uint32_t id;
    float grams;
};

#define CONFIG_MAX_FEEDS 2 // bằng MAX_FEEDS trong FeedSchedule.h

struct FeederConfig
{
    bool hasSchedule;                // có mảng "schedule" (hoặc feed0/feed1 kiểu cũ)
    uint8_t feedCount;               // số phần tử hợp lệ trong schedule
    int h[CONFIG_MAX_FEEDS];
    int m[CONFIG_MAX_FEEDS];
    bool hasGrams;
    float gramsPerMeal;
    bool hasLowFood;                 // ngưỡng cảnh báo sắp hết thức ăn
    float lowFoodG;
    bool hasLowFoodHyst;
    float lowFoodHystG;
};

struct FeederState
{
    bool feeding;
    const char *foodState;  // "PRESENT" / "EMPTY" / "UNKNOWN"
    bool lowFood;           // đang trong trạng thái cảnh báo sắp hết
    float gramsPerMeal;
    int h0, m0, h1, m1;     // -1 nếu chưa đặt
    const char *lastFed;    // "HH:MM" hoặc ""
    float lowFoodG;
    float lowFoodHystG;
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
    // dispensedG < 0: không kèm trường dispensed_g
    bool publishAck(uint32_t id, const char *result, float dispensedG = -1.0f);
    bool publishFeed(const char *mealId, const char *source, float targetG, float dispensedG,
                     float trayBeforeG, int h, int m);
    bool publishMealConsumed(const char *mealId, float consumedG, float trayAfterG, int h, int m);
    bool publishLowFood(bool active, float hopperG, float lowThresholdG);
    bool publishAnomaly(const char *mealId, float consumedG, float z, float threshold,
                        float meanG, float stdG, uint8_t samples);

    // Trả true nếu có lệnh/cấu hình mới (mỗi lệnh chỉ lấy ra 1 lần)
    bool takeFeedCommand(FeedCommand &out);
    bool takeConfig(FeederConfig &out);

    // Callback khi vừa kết nối (lại) thành công — main dùng để gửi lại state
    void onConnected(void (*cb)()) { connectedCb = cb; }

    // Thống kê hàng đợi gửi bù (để log / đo đạc)
    uint16_t queuedCount() const { return qCount; }
    uint32_t droppedCount() const { return qDropped; }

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

    /* ── Hàng đợi gửi bù ── */
    enum QueueTopic : uint8_t
    {
        Q_TELEMETRY,
        Q_EVENT
    };
    struct QueuedMsg
    {
        uint8_t topic;               // QueueTopic
        uint16_t len;                // số byte payload
        char payload[QUEUE_MSG_MAX]; // JSON đã serialize sẵn
    };
    static const uint16_t QUEUE_CAPACITY = 60;     // 60 × 10 s ≈ 10 phút telemetry
    static const uint8_t FLUSH_PER_LOOP = 5;       // gửi tối đa 5 bản tin bù mỗi vòng loop
    QueuedMsg queue[QUEUE_CAPACITY];
    uint16_t qHead;     // vị trí bản tin cũ nhất
    uint16_t qCount;    // số bản tin đang chờ
    uint32_t qDropped;  // số bản tin bị bỏ vì hàng đợi đầy
    uint32_t qFlushed;  // số bản tin đã gửi bù trong đợt hiện tại

    void enqueue(QueueTopic topic, const char *payload, size_t len);
    void flushQueue();
    const char *queueTopicName(uint8_t topic);

    bool reconnect();
    bool publishJson(const char *topic, JsonDocument &doc, bool retained = false,
                     bool queueable = false, QueueTopic qTopic = Q_TELEMETRY);
    void handleMessage(char *topic, byte *payload, unsigned int length);
    static void staticCallback(char *topic, byte *payload, unsigned int length);
    static MqttService *instance;
};

#endif
