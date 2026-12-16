#ifndef SECRETS_H
#define SECRETS_H

// ===== Wi-Fi =====
// Chạy trên Wokwi: SSID "Wokwi-GUEST", mật khẩu để trống ""
#define WIFI_SSID "your_wifi_ssid"
#define WIFI_PASS "your_wifi_password"

// ===== MQTT broker =====
#define MQTT_HOST "broker.hivemq.com"
#define MQTT_PORT 1883
#define MQTT_USER ""   // để trống nếu broker không cần đăng nhập
#define MQTT_PASS ""

// ===== Định danh thiết bị =====
// Topic gốc: ce339/<MQTT_GROUP>/feeder/<DEVICE_ID>/...
#define MQTT_GROUP "N10"
#define DEVICE_ID "01"

#endif
