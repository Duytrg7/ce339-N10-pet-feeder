"""
CE339 Nhom N10 - SV4 (Do dac)
Cong cu thu thap so lieu thuc te qua MQTT broker va luu thanh file CSV trong thu muc data/.

Cai dat thu vien:
    pip install paho-mqtt

Vi du chay:
    1) Ghi log telemetry + event (de do chu ky 10s, hysteresis, z-score):
       python ai/mqtt_logger.py --broker broker.hivemq.com --mode listen --duration 180

    2) Tu dong gui 20 lenh cmd va do do tre cmd -> ack + sai so xa thuc an:
       python ai/mqtt_logger.py --broker broker.hivemq.com --mode benchmark --runs 20 --grams 20
"""

import argparse
import csv
import json
import os
import time
from typing import Optional

try:
    import paho.mqtt.client as mqtt
except ImportError:
    raise SystemExit("Thieu thu vien paho-mqtt. Chay: pip install paho-mqtt")

PREFIX = "ce339/N10/feeder/01"
TOPIC_TELEMETRY = f"{PREFIX}/telemetry"
TOPIC_EVENT = f"{PREFIX}/event"
TOPIC_CMD = f"{PREFIX}/cmd"
TOPIC_ACK = f"{PREFIX}/ack"


class MetricsLogger:
    def __init__(self, data_dir: str):
        self.data_dir = data_dir
        os.makedirs(self.data_dir, exist_ok=True)

        self.telemetry_path = os.path.join(data_dir, "telemetry_log.csv")
        self.latency_path = os.path.join(data_dir, "latency_log.csv")
        self.dispense_path = os.path.join(data_dir, "dispense_accuracy.csv")
        self.event_path = os.path.join(data_dir, "event_log.csv")

        self._init_csv(self.telemetry_path, ["recv_ts_s", "device_ts", "hopper_g", "tray_g", "uptime_ms", "queued"])
        self._init_csv(self.latency_path, ["cmd_id", "sent_ts_s", "ack_ts_s", "latency_s", "action", "grams"])
        self._init_csv(self.dispense_path, ["run_id", "target_g", "actual_g", "error_pct", "ts_s"])
        self._init_csv(self.event_path, ["recv_ts_s", "type", "raw_json"])

        self.pending_cmds: dict[int, dict] = {}
        self.last_tray_g: Optional[float] = None
        self.ack_received_flag = False
        self.last_ack_id: Optional[int] = None

    @staticmethod
    def _init_csv(path: str, headers: list[str]) -> None:
        if not os.path.exists(path):
            with open(path, "w", newline="", encoding="utf-8") as f:
                csv.writer(f).writerow(headers)

    @staticmethod
    def _append_row(path: str, row: list) -> None:
        with open(path, "a", newline="", encoding="utf-8") as f:
            csv.writer(f).writerow(row)

    def on_connect(self, client, userdata, flags, reason_code, properties=None):
        print(f"[MQTT] Connected (code={reason_code}). Subscribing to {PREFIX}/#")
        client.subscribe(f"{PREFIX}/#")

    def on_message(self, client, userdata, msg):
        now = time.time()
        payload_str = msg.payload.decode("utf-8", errors="replace").strip()
        try:
            data = json.loads(payload_str)
        except json.JSONDecodeError:
            data = {"raw": payload_str}

        if msg.topic == TOPIC_TELEMETRY:
            self.last_tray_g = data.get("tray_g")
            self._append_row(
                self.telemetry_path,
                [round(now, 4), data.get("ts", ""), data.get("hopper_g", ""), data.get("tray_g", ""),
                 data.get("uptime_ms", ""), 1 if data.get("queued") else 0],
            )
            print(f"[TELEMETRY] hopper={data.get('hopper_g')}g | tray={data.get('tray_g')}g")

        elif msg.topic == TOPIC_ACK:
            cmd_id = data.get("id")
            if cmd_id in self.pending_cmds:
                sent_info = self.pending_cmds.pop(cmd_id)
                latency = now - sent_info["sent_ts"]
                self._append_row(
                    self.latency_path,
                    [
                        cmd_id,
                        round(sent_info["sent_ts"], 4),
                        round(now, 4),
                        round(latency, 4),
                        sent_info["action"],
                        sent_info["grams"],
                    ],
                )
                print(f"[ACK] id={cmd_id} | latency={latency:.3f}s")
                self.last_ack_id = cmd_id
                self.ack_received_flag = True

        elif msg.topic == TOPIC_EVENT:
            ev_type = data.get("type", "unknown")
            self._append_row(self.event_path, [round(now, 4), ev_type, payload_str])
            print(f"[EVENT] type={ev_type} | {payload_str}")

            # Event "feed" (docs/mqtt-payload.md): target_g + dispensed_g -> sai so xa
            # (chap nhan ca "actual_g" cua ban cu). Bo qua lan xa hen gio (target_g = 0).
            actual = data.get("dispensed_g", data.get("actual_g"))
            if ev_type == "feed" and actual is not None and float(data.get("target_g") or 0) > 0:
                target_g = float(data["target_g"])
                actual_g = float(actual)
                err_pct = (actual_g - target_g) / target_g * 100.0
                self._append_row(
                    self.dispense_path,
                    [data.get("meal_id", ""), target_g, actual_g, round(err_pct, 2), round(now, 4)],
                )


def main():
    parser = argparse.ArgumentParser(description="CE339 N10 MQTT Metrics Logger (SV4)")
    parser.add_argument("--broker", default="broker.hivemq.com", help="Dia chi MQTT broker")
    parser.add_argument("--port", type=int, default=1883, help="Cong TCP MQTT")
    parser.add_argument("--data-dir", default="data", help="Thu muc luu CSV")
    parser.add_argument("--mode", choices=["listen", "benchmark"], default="listen")
    parser.add_argument("--duration", type=int, default=180, help="Thoi gian nghe (giay) o che do listen")
    parser.add_argument("--runs", type=int, default=20, help="So lan gui lenh feed o che do benchmark")
    parser.add_argument("--grams", type=float, default=20.0, help="So gram moi lan feed")
    parser.add_argument("--interval", type=float, default=6.0, help="Thoi gian nghi giua cac lenh (giay)")
    args = parser.parse_args()

    logger = MetricsLogger(args.data_dir)
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.on_connect = logger.on_connect
    client.on_message = logger.on_message
    client.connect(args.broker, args.port, keepalive=60)
    client.loop_start()
    time.sleep(1.5)

    try:
        if args.mode == "listen":
            print(f"[INFO] Dang ghi log trong {args.duration}s... Nhan Ctrl+C de dung som.")
            time.sleep(args.duration)
        else:
            print(f"[INFO] Bat dau do {args.runs} lan lenh cmd -> ack ({args.grams}g/lan)...")
            for run_id in range(1, args.runs + 1):
                payload = {"id": run_id, "action": "feed", "grams": args.grams}
                logger.ack_received_flag = False
                logger.pending_cmds[run_id] = {
                    "sent_ts": time.time(),
                    "action": "feed",
                    "grams": args.grams,
                }
                client.publish(TOPIC_CMD, json.dumps(payload), qos=1)
                print(f"[CMD] Sent id={run_id} ({args.grams}g)")

                # Cho ack toi da 5s
                wait_start = time.time()
                while not logger.ack_received_flag and (time.time() - wait_start) < 5.0:
                    time.sleep(0.05)
                if not logger.ack_received_flag:
                    print(f"[WARN] Timeout ack cho id={run_id}")

                time.sleep(args.interval)
    except KeyboardInterrupt:
        print("\n[INFO] Dung ghi log theo yeu cau.")
    finally:
        client.loop_stop()
        client.disconnect()
        print(f"[DONE] Da luu du lieu tho vao thu muc: {os.path.abspath(args.data_dir)}")


if __name__ == "__main__":
    main()
