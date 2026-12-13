"""Backend N07 Pet Feeder: MQTT -> SQLite -> FastAPI (REST + CSV + chỉ tiêu đo).

Chạy (trong thư mục backend/):
    uvicorn main:app --host 0.0.0.0 --port 8000
Swagger: http://localhost:8000/docs  — Dashboard: http://localhost:8000/
"""
import csv
import io
import logging
import os
import time
from contextlib import asynccontextmanager

from fastapi import FastAPI, HTTPException, Query
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import StreamingResponse
from fastapi.staticfiles import StaticFiles

import db
import mqtt_ingest
from config import MQTT_HOST, TELEMETRY_PERIOD_S, TOPIC_ROOT

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(name)s %(levelname)s %(message)s")
_state: dict = {}


@asynccontextmanager
async def lifespan(app: FastAPI):
    db.init_db()
    if os.getenv("DISABLE_MQTT") != "1":
        _state["mqtt"] = mqtt_ingest.start()
    yield
    if "mqtt" in _state:
        _state["mqtt"].loop_stop()
        _state["mqtt"].disconnect()


app = FastAPI(title="CE339 N07 Pet Feeder — Backend", lifespan=lifespan)
app.add_middleware(CORSMiddleware, allow_origins=["*"], allow_methods=["GET"], allow_headers=["*"])


def _range(hours: float | None, t_from: float | None, t_to: float | None) -> tuple[float, float]:
    now = time.time()
    if hours is not None:
        return now - hours * 3600, now + 60
    return t_from or 0.0, t_to or now + 60


@app.get("/api/health")
def health():
    client = _state.get("mqtt")
    return {"ok": True, "broker": MQTT_HOST, "topic_root": TOPIC_ROOT,
            "mqtt_connected": bool(client and client.is_connected()),
            "devices": {d: v.get("status", "unknown") for d, v in mqtt_ingest.live.items()}}


@app.get("/api/live")
def live():
    """Trạng thái mới nhất từng thiết bị (status, state, config, telemetry)."""
    return mqtt_ingest.live


@app.get("/api/{table}")
def get_table(table: str,
              hours: float | None = Query(None, gt=0, description="N giờ gần nhất"),
              t_from: float | None = Query(None, description="epoch giây"),
              t_to: float | None = None,
              device: str | None = None,
              limit: int = Query(5000, ge=1, le=100_000)):
    if table not in db.TABLES:
        raise HTTPException(404, f"Không có bảng {table}")
    return db.query(table, *_range(hours, t_from, t_to), limit, device)


@app.get("/api/stats/kpi")
def kpi(hours: float | None = Query(None, gt=0), t_from: float | None = None,
        t_to: float | None = None, device: str | None = None,
        period_s: float = TELEMETRY_PERIOD_S):
    return db.stats(*_range(hours, t_from, t_to), period_s, device)


@app.get("/export/{table}.csv")
def export_csv(table: str, hours: float | None = Query(None, gt=0),
               t_from: float | None = None, t_to: float | None = None, device: str | None = None):
    if table not in db.TABLES:
        raise HTTPException(404, f"Không có bảng {table}")
    rows = db.query(table, *_range(hours, t_from, t_to), 1_000_000, device)

    buf = io.StringIO()
    buf.write("﻿")  # BOM: Excel đọc đúng tiếng Việt
    if rows:
        fields = list(rows[0].keys())
        ts_cols = [f for f in fields if f.startswith("ts_")]
        writer = csv.writer(buf)
        writer.writerow(fields + [f"{c}_local" for c in ts_cols])
        for r in rows:
            local = [time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(r[c])) if r[c] else ""
                     for c in ts_cols]
            writer.writerow([r[f] if not isinstance(r[f], dict) else str(r[f]) for f in fields] + local)
    name = f"n07_{table}_{time.strftime('%Y%m%d_%H%M%S')}.csv"
    return StreamingResponse(iter([buf.getvalue()]), media_type="text/csv; charset=utf-8",
                             headers={"Content-Disposition": f'attachment; filename="{name}"'})


# Dashboard tĩnh: http://localhost:8000/
_DASH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "dashboard", "public")
if os.path.isdir(_DASH):
    app.mount("/", StaticFiles(directory=_DASH, html=True), name="dashboard")
