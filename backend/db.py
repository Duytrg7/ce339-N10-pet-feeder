"""Lưu trữ SQLite cho máy cho ăn: telemetry, bữa ăn, sự kiện, lệnh/ack."""
import json
import sqlite3
import threading
import time
from contextlib import contextmanager

from config import DB_PATH

_lock = threading.Lock()

SCHEMA = """
PRAGMA journal_mode=WAL;

-- Mỗi bản tin telemetry (10 s/lần)
CREATE TABLE IF NOT EXISTS telemetry (
    id        INTEGER PRIMARY KEY AUTOINCREMENT,
    device    TEXT NOT NULL,
    ts_recv   REAL NOT NULL,          -- giờ backend nhận (dùng đo chu kỳ)
    ts_dev    REAL,                   -- giờ ESP32 (NTP)
    hopper_g  REAL,
    tray_g    REAL,
    uptime_ms REAL,                   -- đồng hồ chạy của ESP32 (dùng đo chu kỳ)
    queued    INTEGER DEFAULT 0       -- 1 = bản tin gửi bù sau khi mất mạng
);
CREATE INDEX IF NOT EXISTS idx_tel ON telemetry(device, ts_recv);

-- Một dòng / bữa ăn (thay petfeeder/mealLogs của Firebase)
CREATE TABLE IF NOT EXISTS meals (
    meal_id       TEXT PRIMARY KEY,
    device        TEXT NOT NULL,
    source        TEXT,
    ts_feed       REAL,
    target_g      REAL,
    dispensed_g   REAL,
    tray_before_g REAL,
    ts_consumed   REAL,
    consumed_g    REAL,
    tray_after_g  REAL,
    anomaly_z     REAL,
    status        TEXT                -- dispensed | completed
);
CREATE INDEX IF NOT EXISTS idx_meal_ts ON meals(ts_feed);

-- Nhật ký sự kiện gốc (feed, meal_consumed, low_food, anomaly, ...)
CREATE TABLE IF NOT EXISTS events (
    id       INTEGER PRIMARY KEY AUTOINCREMENT,
    device   TEXT NOT NULL,
    ts_recv  REAL NOT NULL,
    type     TEXT NOT NULL,
    payload  TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_evt ON events(ts_recv);

-- Lệnh từ dashboard + phản hồi ack (đo độ trễ)
CREATE TABLE IF NOT EXISTS commands (
    cmd_id       INTEGER NOT NULL,
    device       TEXT NOT NULL,
    action       TEXT,
    grams        REAL,
    ts_cmd       REAL,                -- backend thấy cmd
    ts_ack       REAL,                -- ack đầu tiên (accepted / error_*)
    ts_done      REAL,                -- ack kết thúc (done / done_fallback)
    result       TEXT,
    dispensed_g  REAL,
    PRIMARY KEY (cmd_id, device)
);
"""


@contextmanager
def _conn():
    conn = sqlite3.connect(DB_PATH, timeout=10)
    conn.row_factory = sqlite3.Row
    try:
        yield conn
    finally:
        conn.close()


def _write(sql: str, params=()):
    with _lock, _conn() as c:
        c.execute(sql, params)
        c.commit()


def init_db() -> None:
    with _conn() as c:
        c.executescript(SCHEMA)
        # Nâng cấp DB tạo từ bản cũ (chưa có cột uptime_ms / queued)
        cols = {r["name"] for r in c.execute("PRAGMA table_info(telemetry)")}
        if "uptime_ms" not in cols:
            c.execute("ALTER TABLE telemetry ADD COLUMN uptime_ms REAL")
        if "queued" not in cols:
            c.execute("ALTER TABLE telemetry ADD COLUMN queued INTEGER DEFAULT 0")
        c.commit()


def _num(v):
    try:
        return None if v is None else float(v)
    except (TypeError, ValueError):
        return None


# ───────────── Ghi ─────────────

def save_telemetry(device: str, p: dict, now: float) -> None:
    _write("INSERT INTO telemetry (device, ts_recv, ts_dev, hopper_g, tray_g, uptime_ms, queued) "
           "VALUES (?,?,?,?,?,?,?)",
           (device, now, _num(p.get("ts")), _num(p.get("hopper_g")), _num(p.get("tray_g")),
            _num(p.get("uptime_ms")), 1 if p.get("queued") else 0))


def save_event(device: str, p: dict, now: float) -> None:
    etype = str(p.get("type", "unknown"))
    _write("INSERT INTO events (device, ts_recv, type, payload) VALUES (?,?,?,?)",
           (device, now, etype, json.dumps(p, ensure_ascii=False)))

    meal_id = p.get("meal_id")
    if not meal_id:
        return
    if etype == "feed":
        _write("""INSERT INTO meals (meal_id, device, source, ts_feed, target_g, dispensed_g, tray_before_g, status)
                  VALUES (?,?,?,?,?,?,?,'dispensed')
                  ON CONFLICT(meal_id) DO UPDATE SET source=excluded.source, ts_feed=excluded.ts_feed,
                      target_g=excluded.target_g, dispensed_g=excluded.dispensed_g,
                      tray_before_g=excluded.tray_before_g""",
               (meal_id, device, p.get("source"), now, _num(p.get("target_g")),
                _num(p.get("dispensed_g")), _num(p.get("tray_before_g"))))
    elif etype == "meal_consumed":
        _write("""INSERT INTO meals (meal_id, device, ts_consumed, consumed_g, tray_after_g, status)
                  VALUES (?,?,?,?,?,'completed')
                  ON CONFLICT(meal_id) DO UPDATE SET ts_consumed=excluded.ts_consumed,
                      consumed_g=excluded.consumed_g, tray_after_g=excluded.tray_after_g, status='completed'""",
               (meal_id, device, now, _num(p.get("consumed_g")), _num(p.get("tray_after_g"))))
    elif etype == "anomaly":
        _write("""INSERT INTO meals (meal_id, device, anomaly_z) VALUES (?,?,?)
                  ON CONFLICT(meal_id) DO UPDATE SET anomaly_z=excluded.anomaly_z""",
               (meal_id, device, _num(p.get("z"))))


def save_cmd(device: str, p: dict, now: float) -> None:
    if p.get("id") is None:
        return
    _write("""INSERT INTO commands (cmd_id, device, action, grams, ts_cmd) VALUES (?,?,?,?,?)
              ON CONFLICT(cmd_id, device) DO NOTHING""",
           (int(p["id"]), device, p.get("action"), _num(p.get("grams")), now))


def save_ack(device: str, p: dict, now: float) -> None:
    if p.get("id") is None:
        return
    result = str(p.get("result", ""))
    cmd_id = int(p["id"])
    # đảm bảo có dòng (phòng khi backend khởi động sau lúc gửi cmd)
    _write("INSERT INTO commands (cmd_id, device) VALUES (?,?) ON CONFLICT DO NOTHING", (cmd_id, device))
    if result.startswith("done"):
        _write("""UPDATE commands SET ts_done=?, result=?, dispensed_g=COALESCE(?, dispensed_g)
                  WHERE cmd_id=? AND device=?""",
               (now, result, _num(p.get("dispensed_g")), cmd_id, device))
    else:
        _write("""UPDATE commands SET ts_ack=COALESCE(ts_ack, ?), result=?
                  WHERE cmd_id=? AND device=?""", (now, result, cmd_id, device))


# ───────────── Đọc ─────────────

TABLES = {
    "telemetry": "ts_recv",
    "meals": "ts_feed",
    "events": "ts_recv",
    "commands": "ts_cmd",
}


def query(table: str, t_from: float, t_to: float, limit: int, device: str | None = None) -> list[dict]:
    if table not in TABLES:
        raise ValueError(f"table phải là một trong {list(TABLES)}")
    col = TABLES[table]
    sql = f"SELECT * FROM {table} WHERE {col} BETWEEN ? AND ?"
    params: list = [t_from, t_to]
    if device:
        sql += " AND device = ?"
        params.append(device)
    sql += f" ORDER BY {col} DESC LIMIT ?"
    params.append(limit)
    with _conn() as c:
        rows = [dict(r) for r in c.execute(sql, params)]
    rows.reverse()  # thời gian tăng dần
    for r in rows:
        if "payload" in r:
            r["payload"] = json.loads(r["payload"])
    return rows


def _summary(values: list[float]) -> dict:
    if not values:
        return {"n": 0}
    s = sorted(values)
    n = len(s)
    mean = sum(s) / n
    std = (sum((v - mean) ** 2 for v in s) / n) ** 0.5
    p95 = s[min(n - 1, int(round(0.95 * (n - 1))))]
    return {"n": n, "mean": mean, "std": std, "min": s[0], "max": s[-1], "p95": p95}


def stats(t_from: float, t_to: float, period_s: float, device: str | None = None) -> dict:
    """Số liệu cho bảng 'Chỉ tiêu đo' trong README."""
    tel = query("telemetry", t_from, t_to, 1_000_000, device)
    # Chu kỳ tính theo đồng hồ của ESP32 (uptime_ms), không theo giờ backend nhận:
    # - mô phỏng Wokwi chạy chậm hơn thời gian thực → giờ nhận bị giãn ra
    # - bản tin gửi bù (queued) tới dồn một lúc nhưng uptime_ms vẫn đúng lúc tạo
    # Hiệu ≤ 0 nghĩa là ESP32 vừa khởi động lại → bỏ qua.
    def _interval(a, b):
        if a.get("uptime_ms") is not None and b.get("uptime_ms") is not None:
            d = (b["uptime_ms"] - a["uptime_ms"]) / 1000.0
            return d if d > 0 else None
        return b["ts_recv"] - a["ts_recv"]

    intervals = [d for a, b in zip(tel, tel[1:])
                 if a["device"] == b["device"] and (d := _interval(a, b)) is not None]
    # bỏ khoảng mất kết nối (> 3 chu kỳ) khỏi thống kê chu kỳ, đếm riêng
    gaps = [d for d in intervals if d > 3 * period_s]
    normal = [d for d in intervals if d <= 3 * period_s]
    per = _summary(normal)
    if per["n"]:
        per["deviation_pct"] = abs(per["mean"] - period_s) / period_s * 100
        per["max_deviation_pct"] = max(abs(d - period_s) for d in normal) / period_s * 100
        per["target_s"] = period_s
    per["gaps"] = len(gaps)
    per["basis"] = "uptime_ms" if any(r.get("uptime_ms") is not None for r in tel) else "ts_recv"
    per["queued_samples"] = sum(1 for r in tel if r.get("queued"))

    cmds = query("commands", t_from, t_to, 1_000_000, device)
    lat_ack = [(c["ts_ack"] - c["ts_cmd"]) * 1000 for c in cmds if c["ts_ack"] and c["ts_cmd"]]
    lat_done = [(c["ts_done"] - c["ts_cmd"]) * 1000 for c in cmds if c["ts_done"] and c["ts_cmd"]]
    no_ack = sum(1 for c in cmds if c["ts_cmd"] and not c["ts_ack"] and not c["ts_done"])

    dispense_err = [abs(c["dispensed_g"] - c["grams"]) / c["grams"] * 100
                    for c in cmds if c["dispensed_g"] is not None and c["grams"]]

    return {
        "telemetry_period_s": per,
        "cmd_ack_latency_ms": {**_summary(lat_ack), "no_ack": no_ack},
        "cmd_done_latency_ms": _summary(lat_done),
        "dispense_error_pct": _summary(dispense_err),
    }
