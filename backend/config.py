"""Cấu hình backend — sửa qua biến môi trường, không cần sửa code."""
import os

MQTT_HOST = os.getenv("MQTT_HOST", "broker.hivemq.com")
MQTT_PORT = int(os.getenv("MQTT_PORT", "1883"))
MQTT_USER = os.getenv("MQTT_USER", "")
MQTT_PASS = os.getenv("MQTT_PASS", "")

# Gốc: ce339/<nhóm>/feeder/<device_id>/<loại> — xem docs/mqtt-payload.md
MQTT_GROUP = os.getenv("MQTT_GROUP", "N07")
TOPIC_ROOT = f"ce339/{MQTT_GROUP}/feeder"
TOPIC_SUB = f"{TOPIC_ROOT}/+/#"   # mọi thiết bị, mọi loại topic

DB_PATH = os.getenv("DB_PATH", os.path.join(os.path.dirname(os.path.abspath(__file__)), "petfeeder.db"))

# Chỉ tiêu trong README
TELEMETRY_PERIOD_S = float(os.getenv("TELEMETRY_PERIOD_S", "10"))
