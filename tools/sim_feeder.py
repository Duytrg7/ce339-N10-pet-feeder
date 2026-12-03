"""Giả lập ESP32 máy cho ăn theo docs/mqtt-payload.md.

Dùng để SV3 test dashboard + backend khi firmware MQTT (SV2) chưa xong,
và làm tài liệu tham chiếu hành vi cho firmware.

    python tools/sim_feeder.py                       # broker.hivemq.com
    python tools/sim_feeder.py --host localhost --period 2 --meal-delay 10
"""
import argparse
import json
import random
import threading
import time
from datetime import datetime

import paho.mqtt.client as mqtt

ap = argparse.ArgumentParser()
ap.add_argument("--host", default="broker.hivemq.com")
ap.add_argument("--port", type=int, default=1883)
ap.add_argument("--group", default="N07")
ap.add_argument("--device", default="01")
ap.add_argument("--period", type=float, default=10.0, help="chu kỳ telemetry (s)")
ap.add_argument("--meal-delay", type=float, default=30.0, help="chờ bao lâu thì đo lượng ăn (s)")
ap.add_argument("--latency", type=float, default=0.15, help="độ trễ xử lý lệnh giả lập (s)")
args = ap.parse_args()

BASE = f"ce339/{args.group}/feeder/{args.device}"
lock = threading.Lock()
sim = {
    "hopper": 900.0, "tray": 2.0, "feeding": False,
    "config": {"grams_per_meal": 25.0, "schedule": [{"h": 7, "m": 0}, {"h": 18, "m": 0}],
               "low_food_g": 100.0, "low_food_hyst_g": 20.0},
    "low_food": False,
}


def pub(kind, obj, qos=0, retain=False):
    data = obj if isinstance(obj, str) else json.dumps(obj)
    client.publish(f"{BASE}/{kind}", data, qos=qos, retain=retain)


def food_state():
    return "EMPTY" if sim["hopper"] < 5 else "PRESENT" if sim["hopper"] >= 50 else "UNKNOWN"


def publish_state():
    c = sim["config"]
    pub("state", {"feeding": sim["feeding"], "food_state": food_state(),
                  "grams_per_meal": c["grams_per_meal"], "schedule": c["schedule"],
                  "low_food": sim["low_food"]}, qos=1, retain=True)


def check_low_food():
    c = sim["config"]
    if not sim["low_food"] and sim["hopper"] < c["low_food_g"]:
        sim["low_food"] = True
    elif sim["low_food"] and sim["hopper"] > c["low_food_g"] + c["low_food_hyst_g"]:
        sim["low_food"] = False
    else:
        return
    pub("event", {"ts": int(time.time()), "type": "low_food", "active": sim["low_food"],
                  "hopper_g": round(sim["hopper"], 1)}, qos=1)
    publish_state()


def feed(grams, source, cmd_id=None):
    with lock:
        if sim["feeding"]:
            if cmd_id is not None:
                pub("ack", {"id": cmd_id, "result": "error_busy"}, qos=1)
            return
        sim["feeding"] = True
    if cmd_id is not None:
        pub("ack", {"id": cmd_id, "result": "accepted"}, qos=1)
    publish_state()

    meal_id = datetime.now().strftime("%Y-%m-%d_%H-%M-%S_") + source
    tray_before = sim["tray"]
    time.sleep(1.5)  # servo mở
    dispensed = round(min(sim["hopper"], grams * random.uniform(0.92, 1.06)), 1)
    with lock:
        sim["hopper"] -= dispensed
        sim["tray"] += dispensed
        sim["feeding"] = False
    pub("event", {"ts": int(time.time()), "type": "feed", "meal_id": meal_id, "source": source,
                  "target_g": grams, "dispensed_g": dispensed, "tray_before_g": round(tray_before, 1)}, qos=1)
    if cmd_id is not None:
        pub("ack", {"id": cmd_id, "result": "done", "dispensed_g": dispensed}, qos=1)
    publish_state()
    check_low_food()
    threading.Timer(args.meal_delay, measure_meal, (meal_id, tray_before, dispensed)).start()
    print(f"[FEED] {source} {dispensed}/{grams} g")


def measure_meal(meal_id, tray_before, dispensed):
    eaten_ratio = random.choice([random.uniform(0.85, 1.0)] * 4 + [random.uniform(0.1, 0.4)])
    with lock:
        consumed = round(min(sim["tray"], dispensed * eaten_ratio), 1)
        sim["tray"] -= consumed
    pub("event", {"ts": int(time.time()), "type": "meal_consumed", "meal_id": meal_id,
                  "consumed_g": consumed, "tray_after_g": round(sim["tray"], 1)}, qos=1)
    if eaten_ratio < 0.5:  # minh hoạ sự kiện AI của SV4
        pub("event", {"ts": int(time.time()), "type": "anomaly", "meal_id": meal_id,
                      "consumed_g": consumed, "z": round(random.uniform(-3.5, -2.1), 2), "threshold": -2.0}, qos=1)
    print(f"[MEAL] {meal_id} consumed {consumed} g")


def on_connect(c, userdata, flags, rc, props):
    c.subscribe([(f"{BASE}/cmd", 1), (f"{BASE}/config", 1)])
    pub("status", "online", qos=1, retain=True)
    publish_state()
    print("[MQTT] connected", BASE)


def on_message(c, userdata, msg):
    try:
        p = json.loads(msg.payload)
    except ValueError:
        return
    if msg.topic.endswith("/cmd"):
        time.sleep(args.latency)
        grams = float(p.get("grams", 0))
        if p.get("action") != "feed" or not 5 <= grams <= 300:
            pub("ack", {"id": p.get("id"), "result": "error_invalid_grams"}, qos=1)
            return
        threading.Thread(target=feed, args=(grams, "manual", p.get("id")), daemon=True).start()
    elif msg.topic.endswith("/config"):
        g = float(p.get("grams_per_meal", sim["config"]["grams_per_meal"]))
        if 5 <= g <= 300:
            sim["config"].update({k: v for k, v in p.items() if k in sim["config"]})
            print("[CONFIG]", sim["config"])
            publish_state()


client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"n07-sim-{args.device}-{random.randint(0, 9999)}")
client.will_set(f"{BASE}/status", "offline", qos=1, retain=True)
client.on_connect = on_connect
client.on_message = on_message
client.connect(args.host, args.port, 30)
client.loop_start()

fed_today = set()
try:
    while True:
        with lock:
            if not sim["feeding"]:
                sim["tray"] = max(0.0, sim["tray"] - random.uniform(0, 0.3))
            tel = {"ts": int(time.time()),
                   "hopper_g": round(sim["hopper"] + random.gauss(0, 0.4), 1),
                   "tray_g": round(sim["tray"] + random.gauss(0, 0.2), 1)}
        pub("telemetry", tel)
        now = datetime.now()
        for i, s in enumerate(sim["config"]["schedule"]):
            key = (now.date(), i)
            if s["h"] == now.hour and s["m"] == now.minute and key not in fed_today:
                fed_today.add(key)
                threading.Thread(target=feed, args=(sim["config"]["grams_per_meal"], "schedule"), daemon=True).start()
        time.sleep(args.period)
except KeyboardInterrupt:
    pub("status", "offline", qos=1, retain=True)
    time.sleep(0.3)
