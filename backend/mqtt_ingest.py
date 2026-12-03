"""Subscriber MQTT: ghi mọi bản tin của máy cho ăn vào SQLite."""
import json
import logging
import time

import paho.mqtt.client as mqtt

import db
from config import MQTT_HOST, MQTT_PASS, MQTT_PORT, MQTT_USER, TOPIC_ROOT, TOPIC_SUB

log = logging.getLogger("ingest")

# Trạng thái mới nhất theo thiết bị (status + state là retained nên có ngay khi subscribe)
live: dict[str, dict] = {}

_HANDLERS = {
    "telemetry": db.save_telemetry,
    "event": db.save_event,
    "cmd": db.save_cmd,
    "ack": db.save_ack,
}


def _on_connect(client, userdata, flags, reason_code, properties):
    log.info("MQTT connected (%s) %s:%s, subscribe %s", reason_code, MQTT_HOST, MQTT_PORT, TOPIC_SUB)
    client.subscribe(TOPIC_SUB, qos=1)


def _on_message(client, userdata, msg):
    now = time.time()
    # ce339/N07/feeder/<device>/<kind>
    parts = msg.topic[len(TOPIC_ROOT) + 1:].split("/")
    if len(parts) != 2:
        return
    device, kind = parts
    text = msg.payload.decode("utf-8", errors="replace").strip()
    dev = live.setdefault(device, {})

    if kind == "status":
        dev["status"] = text.strip('"') or "unknown"
        dev["status_ts"] = now
        return

    try:
        payload = json.loads(text) if text else {}
        if not isinstance(payload, dict):
            raise ValueError("không phải JSON object")
    except ValueError as exc:
        log.warning("Bỏ qua %s: %r (%s)", msg.topic, text[:80], exc)
        return

    if kind in ("state", "config"):
        dev[kind] = payload
        return

    handler = _HANDLERS.get(kind)
    if handler:
        try:
            handler(device, payload, now)
        except Exception:  # không để 1 bản tin lỗi làm chết luồng MQTT
            log.exception("Lỗi ghi %s: %s", msg.topic, text[:120])
    if kind == "telemetry":
        dev["telemetry"] = {**payload, "ts_recv": now}


def start() -> mqtt.Client:
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2,
                         client_id=f"n07-backend-{int(time.time()) % 100000}")
    if MQTT_USER:
        client.username_pw_set(MQTT_USER, MQTT_PASS)
    client.on_connect = _on_connect
    client.on_message = _on_message
    client.reconnect_delay_set(min_delay=1, max_delay=30)
    client.connect_async(MQTT_HOST, MQTT_PORT, keepalive=30)
    client.loop_start()
    return client
