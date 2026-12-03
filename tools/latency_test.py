"""Đo chỉ tiêu 'Độ trễ lệnh dashboard -> servo ≤ 2 s' (README): gửi N lệnh cmd, chờ ack.

    python tools/latency_test.py --n 20 --grams 10
Kết quả in ra màn hình + ghi data/latency_<thời gian>.csv.
Backend (nếu đang chạy) cũng tự ghi các lệnh này vào bảng commands.
"""
import argparse
import csv
import json
import os
import statistics
import threading
import time

import paho.mqtt.client as mqtt

ap = argparse.ArgumentParser()
ap.add_argument("--host", default="broker.hivemq.com")
ap.add_argument("--port", type=int, default=1883)
ap.add_argument("--group", default="N07")
ap.add_argument("--device", default="01")
ap.add_argument("--n", type=int, default=20)
ap.add_argument("--grams", type=float, default=10)
ap.add_argument("--gap", type=float, default=6.0, help="giây giữa 2 lệnh (đợi máy xả xong)")
ap.add_argument("--timeout", type=float, default=5.0)
args = ap.parse_args()

BASE = f"ce339/{args.group}/feeder/{args.device}"
sent: dict[int, float] = {}
acks: dict[int, dict] = {}
got = threading.Event()


def on_message(c, u, msg):
    if msg.topic != f"{BASE}/ack":
        return
    try:
        p = json.loads(msg.payload)
    except ValueError:
        return
    cid = p.get("id")
    if cid in sent:
        rec = acks.setdefault(cid, {})
        key = "done" if str(p.get("result", "")).startswith("done") else "ack"
        rec.setdefault(key, time.perf_counter())
        rec.setdefault("result", p.get("result"))
        got.set()


c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
c.on_message = on_message
c.connect(args.host, args.port, 30)
c.subscribe(f"{BASE}/ack", qos=1)
c.loop_start()
time.sleep(1)

rows = []
for i in range(args.n):
    cid = int(time.time() * 1000)
    got.clear()
    sent[cid] = time.perf_counter()
    c.publish(f"{BASE}/cmd", json.dumps({"id": cid, "action": "feed", "grams": args.grams}), qos=1)
    got.wait(args.timeout)
    a = acks.get(cid, {})
    lat = (a["ack"] - sent[cid]) * 1000 if "ack" in a else None
    rows.append({"i": i + 1, "id": cid, "result": a.get("result", "timeout"),
                 "latency_ms": round(lat, 1) if lat else ""})
    print(f"{i + 1:2d}  id={cid}  {rows[-1]['result']:<20} {rows[-1]['latency_ms']} ms")
    time.sleep(args.gap)

ok = [r["latency_ms"] for r in rows if r["latency_ms"] != ""]
if ok:
    print(f"\nn={len(ok)}/{args.n}  mean={statistics.mean(ok):.0f} ms  "
          f"max={max(ok):.0f} ms  <=2000ms: {sum(v <= 2000 for v in ok)}/{len(ok)}")
os.makedirs("data", exist_ok=True)
path = os.path.join("data", f"latency_{time.strftime('%Y%m%d_%H%M%S')}.csv")
with open(path, "w", newline="", encoding="utf-8") as f:
    w = csv.DictWriter(f, fieldnames=rows[0].keys())
    w.writeheader()
    w.writerows(rows)
print("Đã lưu", path)
