// Bản cho wokwi.com: bật chế độ mô phỏng (Wi-Fi Wokwi-GUEST, không RTC, hệ số cân Wokwi)
#define WOKWI_SIM

#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <math.h>

#include "secrets.h"
#include "FeedSchedule.h"
#include "TimeService.h"
#include "Feeder.h"
#include "WeightSensor.h"
#include "MqttService.h"
#include "BuzzerService.h"

/* ── Pin definitions ── */
#define RTC_CLK 14
#define RTC_DAT 27
#define RTC_RST 26

#define SERVO_PIN 32
#define SERVO_OPEN_ANGLE 45

#define HX711_DOUT 25 // Loadcell hộp chứa
#define HX711_SCK 33

#define TRAY_DOUT 23 // Loadcell khay ăn
#define TRAY_SCK 22

#define BUTTON_PIN 18
#define BUZZER_PIN 17           // Buzzer passive
#define BUZZER_ACTIVE_LOW false // true nếu buzzer kêu liên tục khi mức LOW
#define STATUS_LED_PIN 4        // Sáng khi đã kết nối MQTT

/* ── Calibration factors ── */
#ifdef WOKWI_SIM
// Wokwi load cell 5kg: raw 0–2100 cho 0–5 kg → ~0,42 raw/gram
#define HOPPER_CALIB_FACTOR 0.42f
#define TRAY_CALIB_FACTOR 0.42f
#else
#define HOPPER_CALIB_FACTOR 410.13f // Loadcell 5kg thật - hộp chứa
#define TRAY_CALIB_FACTOR -374.17f  // Loadcell 5kg thật - khay ăn
#endif

#define FORCE_TARE_ON_BOOT false

/* ── Wi-Fi ── */
#ifdef WOKWI_SIM
const char *ssid = "Wokwi-GUEST"; // Wokwi luôn dùng mạng này, bỏ qua secrets.h
const char *pass = "";
#else
const char *ssid = WIFI_SSID;
const char *pass = WIFI_PASS;
#endif

/* ── Local config storage ── */
Preferences configPrefs;
float gramsPerMeal = 0.0f;

#define MIN_GRAMS_PER_FEED 5.0f
#define MAX_SAFE_GRAMS_PER_FEED 300.0f
#define HOPPER_FAST_MAX_STEP_G 40.0f

struct PendingMealMeasure
{
  bool active;
  char mealId[48];
  float trayBefore;
  float dispensed;
  uint32_t feedEndTime;
  int hour;
  int minute;
};

char currentMealId[48] = "";
PendingMealMeasure pendingMeal = {false, "", 0.0f, 0.0f, 0, 0, 0};

/* ── Objects ── */
FeedSchedule schedule;
TimeService timeService(RTC_DAT, RTC_CLK, RTC_RST);
Feeder feeder(SERVO_PIN, SERVO_OPEN_ANGLE);
WeightSensor hopperSensor("hopper", HX711_DOUT, HX711_SCK, HOPPER_CALIB_FACTOR);
WeightSensor traySensor("tray", TRAY_DOUT, TRAY_SCK, TRAY_CALIB_FACTOR);
MqttService mqtt;
BuzzerService buzzer(BUZZER_PIN, 7, BUZZER_ACTIVE_LOW); // ledc channel 7

/* ── Timing ── */
unsigned long lastWeightCheck = 0;
unsigned long lastTelemetry = 0;

const unsigned long WEIGHT_INTERVAL = 3000;     // đọc cân mỗi 3 s
const unsigned long TELEMETRY_INTERVAL = 10000; // gửi telemetry mỗi 10 s (yêu cầu đề)

#define DEMO_MODE true
#if DEMO_MODE
const unsigned long MEAL_MEASURE_DELAY = 30UL * 1000UL; // 30 giây cho demo
#else
const unsigned long MEAL_MEASURE_DELAY = 15UL * 60UL * 1000UL; // 15 phút thực tế
#endif

const unsigned long FEED_WEIGHT_INTERVAL = 70; // ms
unsigned long lastFeedWeightRead = 0;

/* ── Wi-Fi ── */
const unsigned long WIFI_CONNECT_TIMEOUT = 15000; // 15 s
const unsigned long WIFI_RETRY_INTERVAL = 30000;  // 30 s
unsigned long lastWiFiRetry = 0;
bool ntpConfigured = false;
bool netSimOff = false; // true khi gõ lệnh "net_off" để giả lập mất mạng

/* ── Trạng thái bữa ăn hiện tại ── */
float trayBeforeMeal = 0;
int mealHour = 0, mealMinute = 0;
bool currentFeedIsWeightBased = false;
float currentFeedTargetGrams = 0;
bool currentFeedFromManual = false;
uint32_t currentCmdId = 0; // id lệnh MQTT đang xử lý (để gửi ack)
char lastFed[6] = "";      // "HH:MM"

/* ── Giá trị cân gần nhất (dùng cho telemetry) ── */
float lastHopperW = 0.0f;
float lastTrayW = 0.0f;
FoodState lastFoodState = FOOD_UNKNOWN;

/* ─────────────────────────── Helpers ─────────────────────────── */

const char *foodStateStr(FoodState fs)
{
  switch (fs)
  {
  case FOOD_PRESENT:
    return "PRESENT";
  case FOOD_EMPTY:
    return "EMPTY";
  default:
    return "UNKNOWN";
  }
}

void makeMealId(RtcDateTime now, const char *source)
{
  snprintf(currentMealId, sizeof(currentMealId),
           "%04d-%02d-%02d_%02d-%02d-%02d_%s",
           now.Year(), now.Month(), now.Day(),
           now.Hour(), now.Minute(), now.Second(),
           source);
}

void publishState()
{
  FeederState s;
  s.feeding = feeder.isFeeding();
  s.lastFed = lastFed;
  s.gramsPerMeal = gramsPerMeal;
  s.h0 = schedule.getHour(0);
  s.m0 = schedule.getMinute(0);
  s.h1 = schedule.getHour(1);
  s.m1 = schedule.getMinute(1);
  mqtt.publishState(s);
}

void onMqttConnected()
{
  digitalWrite(STATUS_LED_PIN, HIGH);
  publishState(); // gửi lại state (retained) mỗi lần kết nối lại
}

void setLastFed(int h, int m)
{
  snprintf(lastFed, sizeof(lastFed), "%02d:%02d", h, m);
}

bool isValidGramsPerFeed(float g)
{
  return g >= MIN_GRAMS_PER_FEED && g <= MAX_SAFE_GRAMS_PER_FEED;
}

void loadLocalConfig()
{
  configPrefs.begin("pet_config", true);
  gramsPerMeal = configPrefs.getFloat("gramsMeal", 0.0f);
  configPrefs.end();

  if (isValidGramsPerFeed(gramsPerMeal))
  {
    Serial.printf("[CONFIG] Loaded gramsPerMeal from NVS: %.1fg\n", gramsPerMeal);
  }
  else
  {
    Serial.println("[CONFIG] No valid gramsPerMeal in NVS");
    gramsPerMeal = 0.0f;
  }
}

void saveGramsPerMeal(float g)
{
  if (!isValidGramsPerFeed(g))
  {
    Serial.printf("[CONFIG] Invalid gramsPerMeal ignored: %.1fg\n", g);
    return;
  }
  if (fabsf(g - gramsPerMeal) < 0.1f)
    return;

  gramsPerMeal = g;
  configPrefs.begin("pet_config", false);
  configPrefs.putFloat("gramsMeal", gramsPerMeal);
  configPrefs.end();

  Serial.printf("[CONFIG] Saved gramsPerMeal to NVS: %.1fg\n", gramsPerMeal);
}

void startOnlineServices()
{
  if (WiFi.status() != WL_CONNECTED)
    return;

  if (!ntpConfigured)
  {
    timeService.setupNTP();
    ntpConfigured = true;
    Serial.println("[NTP] Configured");
  }
}

void beginWiFi()
{
#ifdef WOKWI_SIM
  WiFi.begin(ssid, pass, 6); // kênh 6 giúp Wokwi kết nối nhanh hơn
#else
  WiFi.begin(ssid, pass);
#endif
}

void connectWiFiWithTimeout()
{
  WiFi.mode(WIFI_STA);
  beginWiFi();

  Serial.print("[WIFI] Connecting");
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_CONNECT_TIMEOUT)
  {
    delay(500);
    Serial.print(".");
  }

  if (WiFi.status() == WL_CONNECTED)
  {
    Serial.println("\n[WIFI] Connected");
    Serial.print("[WIFI] IP: ");
    Serial.println(WiFi.localIP());
    startOnlineServices();
  }
  else
  {
    Serial.println("\n[WIFI] Failed. Continue in OFFLINE mode");
  }
}

void handleSerialCommand()
{
  if (!Serial.available())
    return;

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();

  if (cmd == "tare_hopper")
  {
    Serial.println("[CMD] Tare hopper");
    hopperSensor.tare(20);
  }
  else if (cmd == "tare_tray")
  {
    Serial.println("[CMD] Tare tray");
    traySensor.tare(20);
  }
  else if (cmd == "tare_all")
  {
    Serial.println("[CMD] Tare all scales");
    hopperSensor.tare(20);
    traySensor.tare(20);
  }
  else if (cmd == "net_off")
  {
    // Giả lập mất mạng để thử gửi bù (Wokwi không tắt được Wi-Fi từ bên ngoài)
    netSimOff = true;
    WiFi.disconnect();
    Serial.println("[NET] Giả lập MẤT MẠNG. Gõ net_on để kết nối lại");
  }
  else if (cmd == "net_on")
  {
    netSimOff = false;
    lastWiFiRetry = millis();
    beginWiFi();
    Serial.println("[NET] Kết nối lại Wi-Fi...");
  }
  else if (cmd == "queue")
  {
    Serial.printf("[QUEUE] Đang chờ: %u | Đã bỏ: %lu\n",
                  mqtt.queuedCount(), (unsigned long)mqtt.droppedCount());
  }
  else if (cmd == "raw")
  {
    Serial.print("[RAW] Hopper: ");
    Serial.print(hopperSensor.getRawAverage(10));
    Serial.print(" | Tray: ");
    Serial.println(traySensor.getRawAverage(10));
  }
  else
  {
    Serial.println("[CMD] Unknown command");
    Serial.println("Available: tare_hopper, tare_tray, tare_all, raw, net_off, net_on, queue");
  }
}

void startPendingMealMeasure(const char *mealId, float trayBefore, float dispensed, int h, int m)
{
  // Nếu vẫn còn bữa cũ đang chờ đo, kết thúc sớm bữa cũ để tránh ghi đè
  if (pendingMeal.active)
  {
    Serial.println("[MEAL] Warning: previous pending meal exists. Closing it early.");

    float trayNow = traySensor.isReady() ? traySensor.measure() : traySensor.getWeight();
    float consumed = pendingMeal.trayBefore + pendingMeal.dispensed - trayNow;
    if (consumed < 0)
      consumed = 0;

    mqtt.publishMealConsumed(pendingMeal.mealId, consumed, trayNow,
                             pendingMeal.hour, pendingMeal.minute);

    Serial.printf("[MEAL] Previous meal closed early. Consumed: %.1fg\n", consumed);
  }

  pendingMeal.active = true;
  strncpy(pendingMeal.mealId, mealId, sizeof(pendingMeal.mealId) - 1);
  pendingMeal.mealId[sizeof(pendingMeal.mealId) - 1] = '\0';
  pendingMeal.trayBefore = trayBefore;
  pendingMeal.dispensed = dispensed;
  pendingMeal.feedEndTime = millis();
  pendingMeal.hour = h;
  pendingMeal.minute = m;

  Serial.printf("[MEAL] Pending measure started. ID=%s, trayBefore=%.1fg, dispensed=%.1fg\n",
                pendingMeal.mealId, pendingMeal.trayBefore, pendingMeal.dispensed);
}

/* Áp dụng cấu hình nhận từ topic config (lịch + gram/bữa), lưu NVS */
void applyConfig(const FeederConfig &c)
{
  if (c.hasFeed0)
    schedule.setTime(0, c.h0, c.m0);
  if (c.hasFeed1)
    schedule.setTime(1, c.h1, c.m1);

  if (c.hasGrams)
  {
    if (isValidGramsPerFeed(c.gramsPerMeal))
      saveGramsPerMeal(c.gramsPerMeal);
    else
      Serial.printf("[CONFIG] gramsPerMeal out of range: %.1fg\n", c.gramsPerMeal);
  }

  publishState();
}

/* Bắt đầu một lần xả: dùng chung cho lịch, lệnh MQTT và nút bấm */
void startFeed(RtcDateTime now, const char *source, float targetGrams, bool fromManual)
{
  int h = now.Hour();
  int m = now.Minute();

  trayBeforeMeal = traySensor.isReady() ? traySensor.measure() : traySensor.getWeight();
  float currentW = hopperSensor.isReady() ? hopperSensor.measure() : hopperSensor.getWeight();

  bool useWeightBased = targetGrams > 0 && currentW > 0;

  mealHour = h;
  mealMinute = m;
  makeMealId(now, source);

  currentFeedIsWeightBased = useWeightBased;
  currentFeedTargetGrams = targetGrams > 0 ? targetGrams : 0;
  currentFeedFromManual = fromManual;

  setLastFed(h, m);

  if (fromManual)
    mqtt.publishAck(currentCmdId, useWeightBased ? "feeding" : "fallback_feeding");

  if (useWeightBased)
    feeder.feedAmount(targetGrams, currentW);
  else
    feeder.feedOnce();

  publishState(); // feeding = true
}

/* ─────────────────────────── Setup ─────────────────────────── */

void setup()
{
  Serial.begin(115200);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, LOW);

#ifdef WOKWI_SIM
  Serial.println("[BOOT] WOKWI_SIM build");
#endif

  loadLocalConfig();
  schedule.load();
  timeService.begin();

  pinMode(SERVO_PIN, OUTPUT);
  digitalWrite(SERVO_PIN, LOW);
  delay(300);
  feeder.begin();
  hopperSensor.begin(FORCE_TARE_ON_BOOT);
  traySensor.begin(FORCE_TARE_ON_BOOT);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, BUZZER_ACTIVE_LOW ? HIGH : LOW);
  buzzer.begin();

  mqtt.begin(MQTT_HOST, MQTT_PORT, MQTT_USER, MQTT_PASS, MQTT_GROUP, DEVICE_ID);
  mqtt.onConnected(onMqttConnected);

  connectWiFiWithTimeout();
}

/* ─────────────────────────── Loop ─────────────────────────── */

void loop()
{
  // ── Wi-Fi + MQTT ──
  if (WiFi.status() != WL_CONNECTED)
  {
    if (!netSimOff && millis() - lastWiFiRetry >= WIFI_RETRY_INTERVAL)
    {
      lastWiFiRetry = millis();
      Serial.println("[WIFI] Retry connection...");
      WiFi.disconnect();
      beginWiFi();
    }
  }
  else
  {
    startOnlineServices();
  }

  mqtt.loop();
  digitalWrite(STATUS_LED_PIN, mqtt.connected() ? HIGH : LOW);

  static bool lastFeedingState = false;
  static bool wasFeeding = false;

  // ── Cập nhật feeder (đọc cân nhanh khi đang xả) ──
  float hopperWeightForFeeder = hopperSensor.getWeight();

  if (feeder.isFeeding() && millis() - lastFeedWeightRead >= FEED_WEIGHT_INTERVAL)
  {
    lastFeedWeightRead = millis();
    if (hopperSensor.isReady())
    {
      hopperWeightForFeeder = hopperSensor.measureFastFiltered(HOPPER_FAST_MAX_STEP_G);
      Serial.printf("[FEED-WEIGHT] Hopper: %.1fg\n", hopperWeightForFeeder);
    }
  }
  handleSerialCommand();
  feeder.update(hopperWeightForFeeder);
  buzzer.update();

  // ── Thời gian ──
  if (WiFi.status() == WL_CONNECTED && ntpConfigured)
    timeService.syncFromInternet();

  RtcDateTime now = timeService.now();
  bool timeOk = timeService.isValid();
  int h = now.Hour();
  int m = now.Minute();

  if (timeOk)
    schedule.resetDaily(now.Day());

  // ── Cấu hình từ topic config ──
  FeederConfig cfg;
  if (mqtt.takeConfig(cfg))
    applyConfig(cfg);

  // ── Lịch cho ăn (chỉ khi thời gian hợp lệ) ──
  if (timeOk && !feeder.isFeeding())
  {
    for (uint8_t i = 0; i < MAX_FEEDS; i++)
    {
      if (schedule.isTimeToFeed(i, h, m))
      {
        startFeed(now, "schedule", isValidGramsPerFeed(gramsPerMeal) ? gramsPerMeal : 0, false);
        break;
      }
    }
  }

  // ── Lệnh cho ăn từ MQTT ──
  FeedCommand cmd;
  if (mqtt.takeFeedCommand(cmd))
  {
    Serial.printf("[FEED] MQTT feed id=%lu grams=%.1f\n", (unsigned long)cmd.id, cmd.grams);

    if (feeder.isFeeding())
    {
      mqtt.publishAck(cmd.id, "error_busy");
    }
    else if (!isValidGramsPerFeed(cmd.grams))
    {
      mqtt.publishAck(cmd.id, "error_invalid_grams");
    }
    else
    {
      currentCmdId = cmd.id;
      mqtt.publishAck(cmd.id, "accepted");
      startFeed(now, "manual", cmd.grams, true);
    }
  }

  // ── Theo dõi thay đổi trạng thái xả ──
  bool nowFeeding = feeder.isFeeding();
  if (nowFeeding != lastFeedingState)
  {
    lastFeedingState = nowFeeding;
    Serial.println(nowFeeding ? "[FEEDER] ĐANG MỞ" : "[FEEDER] ĐÃ ĐÓNG");
    if (!nowFeeding)
      publishState(); // feeding = false
  }

  // ── Feeder vừa xả xong: ghi log + bắt đầu đếm thời gian đo lượng ăn ──
  if (wasFeeding && !nowFeeding)
  {
    float dispensedG;

    if (currentFeedIsWeightBased && currentFeedTargetGrams > 0)
    {
      dispensedG = feeder.getDispensed();
      Serial.printf("[FEED] Weight-based feed done: %.1fg / %.1fg\n", dispensedG, currentFeedTargetGrams);
      if (currentFeedFromManual)
        mqtt.publishAck(currentCmdId, "done");
    }
    else
    {
      float trayAfterFeed = traySensor.isReady() ? traySensor.measure() : traySensor.getWeight();
      dispensedG = trayAfterFeed - trayBeforeMeal;
      if (dispensedG < 0)
        dispensedG = 0;
      Serial.printf("[FEED] Timed/fallback feed done, estimated: %.1fg\n", dispensedG);
      if (currentFeedFromManual)
        mqtt.publishAck(currentCmdId, "done_fallback");
    }

    mqtt.publishDispensed(currentMealId, currentFeedTargetGrams, dispensedG,
                          trayBeforeMeal, mealHour, mealMinute);
    startPendingMealMeasure(currentMealId, trayBeforeMeal, dispensedG, mealHour, mealMinute);

    Serial.printf("[TRAY] Chờ %.0f giây để đo lượng ăn. Khay trước: %.1fg\n",
                  MEAL_MEASURE_DELAY / 1000.0f, trayBeforeMeal);

    buzzer.mealAlert();
    currentFeedIsWeightBased = false;
    currentFeedTargetGrams = 0;
    currentFeedFromManual = false;
  }
  wasFeeding = nowFeeding;

  // ── Đo lượng tiêu thụ sau MEAL_MEASURE_DELAY ──
  if (pendingMeal.active && millis() - pendingMeal.feedEndTime >= MEAL_MEASURE_DELAY)
  {
    float trayAfter = traySensor.isReady() ? traySensor.measure() : traySensor.getWeight();
    float consumed = pendingMeal.trayBefore + pendingMeal.dispensed - trayAfter;
    if (consumed < 0)
      consumed = 0;

    Serial.printf("[MEAL] Measure done. Before: %.1fg, dispensed: %.1fg, after: %.1fg, consumed: %.1fg\n",
                  pendingMeal.trayBefore, pendingMeal.dispensed, trayAfter, consumed);

    mqtt.publishMealConsumed(pendingMeal.mealId, consumed, trayAfter,
                             pendingMeal.hour, pendingMeal.minute);
    pendingMeal.active = false;
  }

  // ── Đọc cân hộp + khay (mỗi 3 s, khi không xả) ──
  if (!feeder.isFeeding() && millis() - lastWeightCheck >= WEIGHT_INTERVAL)
  {
    lastWeightCheck = millis();

    if (hopperSensor.isReady())
    {
      lastHopperW = hopperSensor.measure();

      FoodState fs = hopperSensor.getFoodState();
      if (fs != lastFoodState)
      {
        // Ngưỡng EMPTY ≤ 5 g / PRESENT > 50 g có trễ → không báo lặp quanh ngưỡng
        lastFoodState = fs;
        mqtt.publishFoodState("hopper", foodStateStr(fs));
      }
    }

    if (traySensor.isReady())
    {
      lastTrayW = traySensor.measure();
      Serial.printf("[SCALE] Hopper: %.1fg | Tray: %.1fg\n", lastHopperW, lastTrayW);
    }
    else
    {
      Serial.println("[TRAY] HX711 not ready");
    }
  }

  // ── Telemetry mỗi 10 s, lịch cố định để chu kỳ không bị trôi ──
  if (millis() - lastTelemetry >= TELEMETRY_INTERVAL)
  {
    lastTelemetry += TELEMETRY_INTERVAL;
    if (millis() - lastTelemetry >= TELEMETRY_INTERVAL)
      lastTelemetry = millis(); // bị trễ quá 1 chu kỳ (vd. vừa reconnect) → đặt lại

    // Luôn tạo telemetry: mất kết nối thì MqttService tự xếp hàng để gửi bù
    bool online = mqtt.connected();
    bool ok = mqtt.publishTelemetry(lastHopperW, lastTrayW,
                                    foodStateStr(lastFoodState), feeder.isFeeding());
    if (online)
      Serial.printf("[MQTT] telemetry %s\n", ok ? "sent" : "FAILED");
  }

  // ── Nút bấm vật lý (chống dội 50 ms) ──
  static bool stableButton = HIGH;
  static bool lastReading = HIGH;
  static unsigned long lastChange = 0;

  bool reading = digitalRead(BUTTON_PIN);
  if (reading != lastReading)
  {
    lastReading = reading;
    lastChange = millis();
  }
  if (millis() - lastChange >= 50 && reading != stableButton)
  {
    stableButton = reading;
    if (stableButton == LOW) // vừa nhấn
    {
      if (feeder.isFeeding())
        Serial.println("[BUTTON] Feeder busy, button ignored");
      else
        startFeed(now, "button", 0, false);
    }
  }
}
