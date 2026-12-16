// Bản cho wokwi.com: bật chế độ mô phỏng (Wi-Fi Wokwi-GUEST, không RTC, hệ số cân Wokwi, giả lập khối lượng)
#define WOKWI_SIM

// SV1 - Firmware: Trinh Minh Duy (23520393) - FreeRTOS tasks & chong doi nut
/*
   Máy cho thú cưng ăn tự động – CE339 nhóm N10
   ------------------------------------------------------------
   ScaleTask        : task FreeRTOS đọc 2 cân (trung vị + EMA), giả lập khối lượng trên Wokwi
   Feeder           : servo xả theo gram (vòng kín theo cân hộp)
   MqttService      : MQTT theo hợp đồng docs/mqtt-payload.md, gửi bù khi mất mạng
   FoodAlertService : cảnh báo sắp hết thức ăn (hysteresis + debounce)
   AnomalyDetector  : z-score phát hiện bỏ ăn sau mỗi bữa
*/
#include <Arduino.h>
#include <WiFi.h>
#include <Preferences.h>
#include <math.h>

#include "secrets.h"
#include "FeedSchedule.h"
#include "TimeService.h"
#include "Feeder.h"
#include "WeightSensor.h"
#include "ScaleTask.h"
#include "MqttService.h"
#include "BuzzerService.h"
#include "FoodAlertService.h"
#include "AnomalyDetector.h"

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

/* ── Cấu hình lưu NVS ── */
Preferences configPrefs;
float gramsPerMeal = 0.0f;
float lowFoodG = 100.0f;    // ngưỡng vào cảnh báo sắp hết (g)
float lowFoodHystG = 20.0f; // độ trễ: thoát cảnh báo khi > lowFoodG + lowFoodHystG

#define MIN_GRAMS_PER_FEED 5.0f
#define MAX_SAFE_GRAMS_PER_FEED 300.0f
#define LOW_FOOD_DEBOUNCE 3 // số lần đo liên tiếp (3 s/lần) để đổi trạng thái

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
ScaleTask scales;
MqttService mqtt;
BuzzerService buzzer(BUZZER_PIN, 7, BUZZER_ACTIVE_LOW); // ledc channel 7
FoodAlertService foodAlert(100.0f, 20.0f, LOW_FOOD_DEBOUNCE);
AnomalyDetector anomaly(14, 5, 2.0f, 2.0f); // 14 bữa gần nhất, cần ≥5 bữa, báo khi z ≤ −2

/* ── Timing ── */
unsigned long lastTelemetry = 0;
const unsigned long TELEMETRY_INTERVAL = 10000; // gửi telemetry mỗi 10 s (yêu cầu đề)

#define DEMO_MODE true
#if DEMO_MODE
const unsigned long MEAL_MEASURE_DELAY = 30UL * 1000UL; // 30 giây cho demo
#else
const unsigned long MEAL_MEASURE_DELAY = 15UL * 60UL * 1000UL; // 15 phút thực tế
#endif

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
const char *currentFeedSource = "schedule";
uint32_t currentCmdId = 0; // id lệnh MQTT đang xử lý (để gửi ack)
char lastFed[6] = "";      // "HH:MM"

// Sau khi servo đóng, chờ 1 lần đo cân thường mới chốt kết quả bữa
// (để số đo khay đã cập nhật sau khi thức ăn rơi xuống)
bool feedFinishing = false;
uint32_t feedFinishSeq = 0;

/* ── Kết quả cân gần nhất (từ ScaleTask) ── */
ScaleReading reading = {0, 0, FOOD_UNKNOWN, 0, 0};
uint32_t lastSeenSeq = 0;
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
  s.foodState = foodStateStr(reading.hopperState);
  s.lowFood = foodAlert.isLowFood();
  s.gramsPerMeal = gramsPerMeal;
  s.h0 = schedule.getHour(0);
  s.m0 = schedule.getMinute(0);
  s.h1 = schedule.getHour(1);
  s.m1 = schedule.getMinute(1);
  s.lastFed = lastFed;
  s.lowFoodG = lowFoodG;
  s.lowFoodHystG = lowFoodHystG;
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

/* ── Lưu / nạp lịch sử z-score để không mất đường nền khi khởi động lại ── */
void saveAnomalyHistory()
{
  float hist[AnomalyDetector::MAX_WINDOW_SIZE];
  uint8_t n = anomaly.copyHistory(hist, AnomalyDetector::MAX_WINDOW_SIZE);
  Preferences p;
  p.begin("anomaly", false);
  p.putBytes("hist", hist, n * sizeof(float));
  p.end();
}

void loadAnomalyHistory()
{
  float hist[AnomalyDetector::MAX_WINDOW_SIZE];
  Preferences p;
  p.begin("anomaly", true);
  size_t bytes = p.getBytesLength("hist");
  uint8_t n = 0;
  if (bytes > 0 && bytes <= sizeof(hist))
    n = p.getBytes("hist", hist, bytes) / sizeof(float);
  p.end();
  anomaly.loadHistory(hist, n);
  Serial.printf("[AI] Nạp %u bữa lịch sử cho z-score\n", n);
}

void clearAnomalyHistory()
{
  anomaly.reset();
  saveAnomalyHistory();
  Serial.println("[AI] Đã xoá đường nền z-score");
}

void loadLocalConfig()
{
  configPrefs.begin("pet_config", true);
  gramsPerMeal = configPrefs.getFloat("gramsMeal", 0.0f);
  lowFoodG = configPrefs.getFloat("lowFoodG", 100.0f);
  lowFoodHystG = configPrefs.getFloat("lowFoodHyst", 20.0f);
  configPrefs.end();

  if (!isValidGramsPerFeed(gramsPerMeal))
    gramsPerMeal = 0.0f;

  foodAlert.setThresholds(lowFoodG, lowFoodHystG, LOW_FOOD_DEBOUNCE);
  Serial.printf("[CONFIG] gramsPerMeal=%.1fg | low_food=%.0fg (+%.0fg)\n",
                gramsPerMeal, lowFoodG, lowFoodHystG);
}

void saveConfigFloat(const char *key, float v)
{
  configPrefs.begin("pet_config", false);
  configPrefs.putFloat(key, v);
  configPrefs.end();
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

void printHelp()
{
  Serial.println("Lệnh: tare_hopper | tare_tray | tare_all | raw | net_off | net_on | queue | ai_reset");
#ifdef WOKWI_SIM
  Serial.println("Giả lập: stock <g> (nạp hộp) | eat <0-100> (% khẩu phần thú ăn) | clean (dọn khay) | sim");
#endif
}

void handleSerialCommand()
{
  if (!Serial.available())
    return;

  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  String arg = "";
  int sp = cmd.indexOf(' ');
  if (sp > 0)
  {
    arg = cmd.substring(sp + 1);
    cmd = cmd.substring(0, sp);
  }

  if (cmd == "tare_hopper")
    scales.requestTare(1);
  else if (cmd == "tare_tray")
    scales.requestTare(2);
  else if (cmd == "tare_all")
    scales.requestTare(3);
  else if (cmd == "raw")
    scales.requestRaw();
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
  else if (cmd == "ai_reset")
    clearAnomalyHistory();
#ifdef WOKWI_SIM
  else if (cmd == "stock")
    scales.simSetStock(arg.toFloat());
  else if (cmd == "eat")
    scales.simSetAppetite(arg.toFloat());
  else if (cmd == "clean")
    scales.simCleanTray();
  else if (cmd == "sim")
    scales.simPrint();
#endif
  else
    printHelp();
}

void startPendingMealMeasure(const char *mealId, float trayBefore, float dispensed, int h, int m)
{
  // Nếu vẫn còn bữa cũ đang chờ đo, kết thúc sớm bữa cũ để tránh ghi đè
  if (pendingMeal.active)
  {
    float consumed = pendingMeal.trayBefore + pendingMeal.dispensed - reading.trayG;
    if (consumed < 0)
      consumed = 0;
    mqtt.publishMealConsumed(pendingMeal.mealId, consumed, reading.trayG,
                             pendingMeal.hour, pendingMeal.minute);
    Serial.printf("[MEAL] Bữa trước kết thúc sớm. Đã ăn: %.1fg\n", consumed);
  }

  pendingMeal.active = true;
  strncpy(pendingMeal.mealId, mealId, sizeof(pendingMeal.mealId) - 1);
  pendingMeal.mealId[sizeof(pendingMeal.mealId) - 1] = '\0';
  pendingMeal.trayBefore = trayBefore;
  pendingMeal.dispensed = dispensed;
  pendingMeal.feedEndTime = millis();
  pendingMeal.hour = h;
  pendingMeal.minute = m;
}

/* Áp dụng cấu hình nhận từ topic config, lưu NVS */
void applyConfig(const FeederConfig &c)
{
  if (c.hasSchedule)
  {
    for (uint8_t i = 0; i < c.feedCount; i++)
      schedule.setTime(i, c.h[i], c.m[i]);
  }

  if (c.hasGrams)
  {
    if (!isValidGramsPerFeed(c.gramsPerMeal))
    {
      Serial.printf("[CONFIG] grams_per_meal ngoài khoảng 5–300: %.1fg\n", c.gramsPerMeal);
    }
    else if (fabsf(c.gramsPerMeal - gramsPerMeal) >= 0.1f)
    {
      // Khẩu phần đổi > 20% → lượng ăn cũ không còn là đường nền đúng
      if (gramsPerMeal > 0 && fabsf(c.gramsPerMeal - gramsPerMeal) > 0.2f * gramsPerMeal)
        clearAnomalyHistory();
      gramsPerMeal = c.gramsPerMeal;
      saveConfigFloat("gramsMeal", gramsPerMeal);
      Serial.printf("[CONFIG] gramsPerMeal = %.1fg\n", gramsPerMeal);
    }
  }

  if (c.hasLowFood || c.hasLowFoodHyst)
  {
    if (c.hasLowFood && c.lowFoodG >= 0 && c.lowFoodG <= 5000)
      lowFoodG = c.lowFoodG;
    if (c.hasLowFoodHyst && c.lowFoodHystG >= 1 && c.lowFoodHystG <= 1000)
      lowFoodHystG = c.lowFoodHystG;
    foodAlert.setThresholds(lowFoodG, lowFoodHystG, LOW_FOOD_DEBOUNCE);
    saveConfigFloat("lowFoodG", lowFoodG);
    saveConfigFloat("lowFoodHyst", lowFoodHystG);
    Serial.printf("[CONFIG] low_food = %.0fg, thoát khi > %.0fg\n", lowFoodG, lowFoodG + lowFoodHystG);
  }

  publishState();
}

/* Bắt đầu một lần xả: dùng chung cho lịch, lệnh MQTT và nút bấm */
void startFeed(RtcDateTime now, const char *source, float targetGrams, bool fromManual)
{
  int h = now.Hour();
  int m = now.Minute();

  trayBeforeMeal = reading.trayG;
  float currentW = reading.hopperG;

  bool useWeightBased = targetGrams > 0 && currentW > 0;

  mealHour = h;
  mealMinute = m;
  makeMealId(now, source);

  currentFeedIsWeightBased = useWeightBased;
  currentFeedTargetGrams = targetGrams > 0 ? targetGrams : 0;
  currentFeedFromManual = fromManual;
  currentFeedSource = source;

  setLastFed(h, m);

  if (fromManual)
    mqtt.publishAck(currentCmdId, useWeightBased ? "feeding" : "fallback_feeding");

  if (useWeightBased)
    feeder.feedAmount(targetGrams, currentW);
  else
    feeder.feedOnce();

  scales.setFeeding(true); // chuyển task cân sang đọc nhanh ngay
  publishState();          // feeding = true
}

/* Chốt kết quả một lần xả: ack, event feed, bắt đầu chờ đo lượng ăn */
void finishFeed()
{
  float dispensedG;
  if (currentFeedIsWeightBased && currentFeedTargetGrams > 0)
  {
    dispensedG = feeder.getDispensed();
    Serial.printf("[FEED] Xả theo gram xong: %.1fg / %.1fg\n", dispensedG, currentFeedTargetGrams);
  }
  else
  {
    dispensedG = reading.trayG - trayBeforeMeal;
    if (dispensedG < 0)
      dispensedG = 0;
    Serial.printf("[FEED] Xả hẹn giờ xong, ước lượng: %.1fg\n", dispensedG);
  }

  if (currentFeedFromManual)
    mqtt.publishAck(currentCmdId, currentFeedIsWeightBased ? "done" : "done_fallback", dispensedG);

  mqtt.publishFeed(currentMealId, currentFeedSource, currentFeedTargetGrams, dispensedG,
                   trayBeforeMeal, mealHour, mealMinute);
  startPendingMealMeasure(currentMealId, trayBeforeMeal, dispensedG, mealHour, mealMinute);
  scales.simServed(dispensedG); // chỉ có tác dụng trên Wokwi

  Serial.printf("[TRAY] Chờ %.0f s để đo lượng ăn. Khay trước: %.1fg\n",
                MEAL_MEASURE_DELAY / 1000.0f, trayBeforeMeal);

  buzzer.mealAlert();
  currentFeedIsWeightBased = false;
  currentFeedTargetGrams = 0;
  currentFeedFromManual = false;
  publishState(); // feeding = false
}

/* Đo lượng đã ăn, chạy z-score, gửi event */
void finishMealMeasure()
{
  float trayAfter = reading.trayG;
  float consumed = pendingMeal.trayBefore + pendingMeal.dispensed - trayAfter;
  if (consumed < 0)
    consumed = 0;

  Serial.printf("[MEAL] Trước %.1fg + xả %.1fg − sau %.1fg = đã ăn %.1fg\n",
                pendingMeal.trayBefore, pendingMeal.dispensed, trayAfter, consumed);
  mqtt.publishMealConsumed(pendingMeal.mealId, consumed, trayAfter,
                           pendingMeal.hour, pendingMeal.minute);

  AnomalyResult r = anomaly.evaluate(consumed);
  saveAnomalyHistory();
  if (!r.ready)
  {
    Serial.printf("[AI] Đang học đường nền: %u/5 bữa\n", r.sampleCount);
  }
  else
  {
    Serial.printf("[AI] z = %.2f (trung bình %.1fg, độ lệch %.1fg) → %s\n",
                  r.zScore, r.mean, r.stdDev, r.isAnomaly ? "BẤT THƯỜNG" : "bình thường");
    if (r.isAnomaly)
    {
      mqtt.publishAnomaly(pendingMeal.mealId, consumed, r.zScore, -anomaly.getZThreshold(),
                          r.mean, r.stdDev, r.sampleCount);
      buzzer.mealAlert();
    }
  }
  pendingMeal.active = false;
}

/* Chạy mỗi lần ScaleTask có số đo thường mới (~3 s) */
void onNewReading()
{
  // Trạng thái có/hết thức ăn đổi → cập nhật state
  if (reading.hopperState != lastFoodState)
  {
    lastFoodState = reading.hopperState;
    publishState();
  }

  // Cảnh báo sắp hết thức ăn (hysteresis + debounce)
  FoodAlertTransition t = foodAlert.update(reading.hopperG);
  if (t == FoodAlertTransition::ENTER_LOW_FOOD)
  {
    Serial.printf("[FOOD] SẮP HẾT: hộp %.1fg ≤ %.0fg\n", reading.hopperG, lowFoodG);
    mqtt.publishLowFood(true, reading.hopperG, lowFoodG);
    buzzer.mealAlert();
    publishState();
  }
  else if (t == FoodAlertTransition::RECOVERED)
  {
    Serial.printf("[FOOD] Đã nạp lại: hộp %.1fg\n", reading.hopperG);
    mqtt.publishLowFood(false, reading.hopperG, lowFoodG);
    publishState();
  }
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
  loadAnomalyHistory();
  schedule.load();
  timeService.begin();

  pinMode(SERVO_PIN, OUTPUT);
  digitalWrite(SERVO_PIN, LOW);
  delay(300);
  feeder.begin();
  hopperSensor.begin(FORCE_TARE_ON_BOOT);
  traySensor.begin(FORCE_TARE_ON_BOOT);
  scales.begin(&hopperSensor, &traySensor, &feeder);

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, BUZZER_ACTIVE_LOW ? HIGH : LOW);
  buzzer.begin();

  mqtt.begin(MQTT_HOST, MQTT_PORT, MQTT_USER, MQTT_PASS, MQTT_GROUP, DEVICE_ID);
  mqtt.onConnected(onMqttConnected);

  connectWiFiWithTimeout();
  printHelp();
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

  // ── Cân: lấy bản sao số đo mới nhất từ task ──
  reading = scales.get();
  bool newReading = reading.seq != lastSeenSeq;
  lastSeenSeq = reading.seq;

  // ── Feeder ──
  handleSerialCommand();
  bool wasFeeding = feeder.isFeeding();
  feeder.update(reading.hopperG);
  buzzer.update();
  bool nowFeeding = feeder.isFeeding();
  scales.setFeeding(nowFeeding);

  if (wasFeeding && !nowFeeding)
  {
    Serial.println("[FEEDER] ĐÃ ĐÓNG");
    feedFinishing = true;
    feedFinishSeq = reading.seq;
  }
  // Chốt bữa sau khi có ít nhất 1 lần đo thường mới (khay đã cập nhật)
  if (feedFinishing && reading.seq != feedFinishSeq)
  {
    feedFinishing = false;
    finishFeed();
  }

  if (newReading)
    onNewReading();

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

  bool busy = feeder.isFeeding() || feedFinishing;

  // ── Lịch cho ăn (chỉ khi thời gian hợp lệ) ──
  if (timeOk && !busy)
  {
    for (uint8_t i = 0; i < MAX_FEEDS; i++)
    {
      if (schedule.isTimeToFeed(i, h, m))
      {
        startFeed(now, "schedule", isValidGramsPerFeed(gramsPerMeal) ? gramsPerMeal : 0, false);
        busy = true;
        break;
      }
    }
  }

  // ── Lệnh cho ăn từ MQTT ──
  FeedCommand cmd;
  if (mqtt.takeFeedCommand(cmd))
  {
    Serial.printf("[FEED] MQTT feed id=%lu grams=%.1f\n", (unsigned long)cmd.id, cmd.grams);

    if (busy)
      mqtt.publishAck(cmd.id, "error_busy");
    else if (!isValidGramsPerFeed(cmd.grams))
      mqtt.publishAck(cmd.id, "error_invalid_grams");
    else
    {
      currentCmdId = cmd.id;
      mqtt.publishAck(cmd.id, "accepted");
      startFeed(now, "manual", cmd.grams, true);
      busy = true;
    }
  }

  // ── Đo lượng tiêu thụ sau MEAL_MEASURE_DELAY ──
  if (pendingMeal.active && !busy && millis() - pendingMeal.feedEndTime >= MEAL_MEASURE_DELAY)
    finishMealMeasure();

  // ── Telemetry mỗi 10 s, lịch cố định để chu kỳ không bị trôi ──
  if (millis() - lastTelemetry >= TELEMETRY_INTERVAL)
  {
    lastTelemetry += TELEMETRY_INTERVAL;
    if (millis() - lastTelemetry >= TELEMETRY_INTERVAL)
      lastTelemetry = millis(); // bị trễ quá 1 chu kỳ (vd. vừa reconnect) → đặt lại

    // Luôn tạo telemetry: mất kết nối thì MqttService tự xếp hàng để gửi bù
    bool online = mqtt.connected();
    bool ok = mqtt.publishTelemetry(reading.hopperG, reading.trayG,
                                    foodStateStr(reading.hopperState), feeder.isFeeding());
    if (online)
      Serial.printf("[MQTT] telemetry %s\n", ok ? "sent" : "FAILED");
  }

  // ── Nút bấm vật lý (chống dội 50 ms) ──
  static bool stableButton = HIGH;
  static bool lastReading = HIGH;
  static unsigned long lastChange = 0;

  bool btn = digitalRead(BUTTON_PIN);
  if (btn != lastReading)
  {
    lastReading = btn;
    lastChange = millis();
  }
  if (millis() - lastChange >= 50 && btn != stableButton)
  {
    stableButton = btn;
    if (stableButton == LOW) // vừa nhấn
    {
      if (busy)
        Serial.println("[BUTTON] Máy đang bận, bỏ qua");
      else
        startFeed(now, "button", isValidGramsPerFeed(gramsPerMeal) ? gramsPerMeal : 0, false);
    }
  }

  delay(5); // nhường CPU cho task khác trên core 1
}
