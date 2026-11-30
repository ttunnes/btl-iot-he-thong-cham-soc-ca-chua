import io
import sqlite3
import time
from contextlib import closing, contextmanager
from datetime import datetime
from pathlib import Path
from typing import Any, Dict, Iterator, Optional

import numpy as np
import requests
import uvicorn
from fastapi import FastAPI, File, Form, HTTPException, Query, UploadFile
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
from PIL import Image
from pydantic import BaseModel
if __package__:
    from . import mobile_events
else:
    import mobile_events

# ================= 1. CẤU HÌNH ĐƯỜNG DẪN & MÔ HÌNH AI =================
BASE_DIR = Path(__file__).resolve().parent
UPLOAD_DIR = BASE_DIR / "uploads"
LATEST_IMG_PATH = BASE_DIR / "latest.jpg"
DB_PATH = BASE_DIR / "tomato_history.db"
MODEL_PATH = BASE_DIR / "tomato_best.keras"

UPLOAD_DIR.mkdir(parents=True, exist_ok=True)

# Thứ tự nhãn theo bảng chữ cái mặc định của Keras
CLASS_NAMES = ["flowering", "fruiting", "seedling"]
CONFIDENCE_THRESHOLD = 50.0  # Dưới 50% -> gán nhãn "unknown"

TARGET_MOISTURE_MAP = {
    "seedling": 65,
    "flowering": 70,
    "fruiting": 75,
    "unknown": 65,
}

# Tải mô hình Keras
ai_model = None
MODEL_IMG_SIZE = (224, 224)

try:
    import tensorflow as tf

    if MODEL_PATH.exists():
        ai_model = tf.keras.models.load_model(MODEL_PATH)
        input_shape = ai_model.input_shape
        if isinstance(input_shape, tuple) and len(input_shape) >= 3 and input_shape[1] and input_shape[2]:
            MODEL_IMG_SIZE = (int(input_shape[1]), int(input_shape[2]))
        print(f"[AI] Da tai model thanh cong: {MODEL_PATH.name} | Input size: {MODEL_IMG_SIZE}")
    else:
        print(f"[AI] Khong tim thay file model tai {MODEL_PATH}")
except Exception as e:
    print(f"[AI] Loi khi tai model Keras: {e}")


# ================= 2. KHỞI TẠO FASTAPI & CORS =================
app = FastAPI(title="Smart Tomato IoT Server")

app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_credentials=True,
    allow_methods=["*"],
    allow_headers=["*"],
)

app.mount("/uploads", StaticFiles(directory=str(UPLOAD_DIR)), name="uploads")


# ================= 3. DATABASE SQLITE =================
def now_str() -> str:
    return datetime.now().strftime("%Y-%m-%d %H:%M:%S")


@contextmanager
def get_db_conn() -> Iterator[sqlite3.Connection]:
    with closing(sqlite3.connect(DB_PATH)) as conn, conn:
        conn.row_factory = sqlite3.Row
        yield conn


def init_db() -> None:
    with get_db_conn() as conn:
        conn.execute(
            """
            CREATE TABLE IF NOT EXISTS history (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                timestamp TEXT NOT NULL,
                image_url TEXT,
                stage TEXT DEFAULT 'unknown',
                confidence REAL DEFAULT 0.0,
                target_moisture INTEGER DEFAULT 65,
                soil_dry INTEGER DEFAULT 0,
                soil_percent INTEGER DEFAULT 80,
                water_distance_cm REAL DEFAULT -1.0,
                water_percent INTEGER DEFAULT -1,
                water_low INTEGER DEFAULT 0,
                pump_on INTEGER DEFAULT 0,
                action TEXT DEFAULT 'NO_WATER',
                note TEXT DEFAULT ''
            )
            """
        )
        existing_cols = {row["name"] for row in conn.execute("PRAGMA table_info(history)").fetchall()}
        migrations = {
            "confidence": "REAL DEFAULT 0.0",
            "target_moisture": "INTEGER DEFAULT 65",
            "soil_percent": "INTEGER DEFAULT 80",
            "water_low": "INTEGER DEFAULT 0",
            "pump_on": "INTEGER DEFAULT 0",
            "note": "TEXT DEFAULT ''",
        }
        for col, col_def in migrations.items():
            if col not in existing_cols:
                conn.execute(f"ALTER TABLE history ADD COLUMN {col} {col_def}")
        mobile_events.initialize(conn)
        conn.commit()


def insert_history(record: Dict[str, Any], mobile_kind: Optional[str] = None) -> None:
    with get_db_conn() as conn:
        conn.execute(
            """
            INSERT INTO history (
                timestamp, image_url, stage, confidence, target_moisture,
                soil_dry, soil_percent, water_distance_cm, water_percent,
                water_low, pump_on, action, note
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
            """,
            (
                record.get("timestamp", now_str()),
                record.get("image_url", ""),
                record.get("stage", "unknown"),
                float(record.get("confidence", 0.0) or 0.0),
                int(record.get("target_moisture", 65)),
                1 if record.get("soil_dry") else 0,
                int(record.get("soil_percent", 80)),
                float(record.get("water_distance_cm", -1.0)),
                int(record.get("water_percent", -1)),
                1 if record.get("water_low") else 0,
                1 if record.get("pump_on") else 0,
                record.get("action", "NO_WATER"),
                record.get("note", ""),
            ),
        )
        if mobile_kind:
            mobile_events.record_sample(conn, record, mobile_kind)
        conn.commit()


def update_latest_history_image(
    image_url: str,
    stage: str,
    confidence: float,
    target_moisture: int,
    note: str = "Đã ghi đè ảnh demo thủ công",
) -> bool:
    with get_db_conn() as conn:
        row = conn.execute("SELECT id FROM history ORDER BY timestamp DESC, id DESC LIMIT 1").fetchone()
        if not row:
            return False
        conn.execute(
            """
            UPDATE history
            SET image_url = ?, stage = ?, confidence = ?, target_moisture = ?, note = ?
            WHERE id = ?
            """,
            (image_url, stage, confidence, target_moisture, note, row["id"]),
        )
        conn.commit()
        return True


# ================= 4. TRẠNG THÁI HỆ THỐNG HIỆN TẠI =================
device_ip: Optional[str] = None

latest_state: Dict[str, Any] = {
    "timestamp": "",
    "image_url": "/latest.jpg" if LATEST_IMG_PATH.exists() else "",
    "stage": "unknown",
    "confidence": 0.0,
    "target_moisture": 65,
    "soil_dry": False,
    "soil_percent": 80,
    "water_distance_cm": -1.0,
    "water_percent": -1,
    "water_low": False,
    "pump_on": False,
    "auto_locked": False,
    "action": "NO_WATER",
    "device_ip": None,
}


def get_target_moisture(stage: str) -> int:
    return TARGET_MOISTURE_MAP.get((stage or "unknown").lower(), 65)


def load_latest_state_from_db() -> None:
    with get_db_conn() as conn:
        row = conn.execute("SELECT * FROM history ORDER BY timestamp DESC, id DESC LIMIT 1").fetchone()
    if row:
        latest_state.update(
            {
                "timestamp": row["timestamp"],
                "image_url": row["image_url"] or ("/latest.jpg" if LATEST_IMG_PATH.exists() else ""),
                "stage": row["stage"] or "unknown",
                "confidence": float(row["confidence"] or 0.0),
                "target_moisture": int(row["target_moisture"] or get_target_moisture(row["stage"])),
                "soil_dry": bool(row["soil_dry"]),
                "soil_percent": int(
                    row["soil_percent"] if row["soil_percent"] is not None else (35 if row["soil_dry"] else 80)
                ),
                "water_distance_cm": float(row["water_distance_cm"] if row["water_distance_cm"] is not None else -1.0),
                "water_percent": int(row["water_percent"] if row["water_percent"] is not None else -1),
                "water_low": bool(row["water_low"]),
                "pump_on": False,
                "action": row["action"] or "NO_WATER",
            }
        )


def save_image_bytes(image_bytes: bytes, update_latest: bool = True) -> str:
    filename = datetime.now().strftime("%Y%m%d_%H%M%S_%f")[:-3] + ".jpg"
    file_path = UPLOAD_DIR / filename
    with open(file_path, "wb") as f:
        f.write(image_bytes)
    if update_latest:
        with open(LATEST_IMG_PATH, "wb") as f:
            f.write(image_bytes)
    return f"/uploads/{filename}"


def predict_stage(image_bytes: bytes) -> tuple[str, float]:
    if ai_model is None:
        return "unknown", 0.0
    try:
        img = Image.open(io.BytesIO(image_bytes)).convert("RGB").resize(MODEL_IMG_SIZE)
        arr = np.array(img, dtype=np.float32)
        # Nếu mô hình lúc train không có lớp Rescaling(1./255) bên trong, bỏ dấu # ở dòng dưới:
        # arr = arr / 255.0
        batch = np.expand_dims(arr, axis=0)
        preds = ai_model.predict(batch, verbose=0)[0]
        idx = int(np.argmax(preds))
        conf = float(preds[idx]) * 100.0
        if idx >= len(CLASS_NAMES) or conf < CONFIDENCE_THRESHOLD:
            return "unknown", round(conf, 1)
        return CLASS_NAMES[idx], round(conf, 1)
    except Exception as e:
        print(f"[AI] Loi phan loai anh: {e}")
        return "unknown", 0.0


def sync_stage_to_esp32(stage: str) -> None:
    if not device_ip:
        return
    try:
        requests.post(f"http://{device_ip}/stage", data={"stage": stage}, timeout=4)
    except Exception as e:
        print(f"[ESP32] Khong dong bo duoc giai doan xuong ESP32: {e}")


def require_device_ip() -> str:
    if not device_ip:
        raise HTTPException(
            status_code=503,
            detail="ESP32-CAM chưa kết nối hoặc chưa đăng ký IP với Server!",
        )
    return device_ip


init_db()
load_latest_state_from_db()


# ================= 5. SCHEMA DỮ LIỆU TỪ ESP32-CAM =================
class RegisterPayload(BaseModel):
    ip: str


class AlertPayload(BaseModel):
    type: str = "LOW_WATER"
    reason: str = "PUMP_STOPPED_LOW_WATER"
    water_distance_cm: float = -1.0
    water_percent: int = -1
    pump_on: bool = False
    message: str = ""


class WateringDonePayload(BaseModel):
    mode: str = "AUTO"
    reason: str = "AUTO_TARGET_REACHED"
    stage: str = "unknown"
    target_moisture: int = 65
    soil_dry: bool = False
    soil_percent: int = 80
    water_distance_cm: float = -1.0
    water_percent: int = -1
    pump_on: bool = False
    cycles_done: int = 0
    auto_locked: bool = False


# ================= 6. ENDPOINT PHỤC VỤ GIAO DIỆN & ẢNH =================
@app.get("/")
def serve_index():
    index_path = BASE_DIR / "index.html"
    if not index_path.exists():
        raise HTTPException(status_code=404, detail="Không tìm thấy index.html")
    return FileResponse(index_path)


@app.get("/latest.jpg")
def serve_latest_image():
    if not LATEST_IMG_PATH.exists():
        raise HTTPException(status_code=404, detail="Chưa có ảnh mới nhất")
    return FileResponse(LATEST_IMG_PATH, media_type="image/jpeg")


@app.get("/api/status")
def get_status():
    return {**latest_state, "device_ip": device_ip}


@app.get("/api/mobile/events")
def mobile_notification_feed(after: Optional[int] = Query(None, ge=0), generation: str = ""):
    with get_db_conn() as conn:
        return mobile_events.get_events(conn, after, generation)


@app.get("/api/mobile/notifications")
def mobile_notification_history(before: Optional[int] = Query(None, ge=1)):
    with get_db_conn() as conn:
        return mobile_events.notification_history(conn, before)


@app.get("/api/history")
def get_history(page: int = Query(1, ge=1), limit: int = Query(10, ge=1, le=100)):
    offset = (page - 1) * limit
    with get_db_conn() as conn:
        total = conn.execute("SELECT COUNT(*) FROM history").fetchone()[0]
        rows = conn.execute(
            "SELECT * FROM history ORDER BY timestamp DESC, id DESC LIMIT ? OFFSET ?",
            (limit, offset),
        ).fetchall()

    items = [
        {
            "id": r["id"],
            "timestamp": r["timestamp"],
            "image_url": r["image_url"],
            "stage": r["stage"],
            "confidence": r["confidence"],
            "target_moisture": r["target_moisture"],
            "soil_dry": bool(r["soil_dry"]),
            "soil_percent": r["soil_percent"],
            "water_distance_cm": r["water_distance_cm"],
            "water_percent": r["water_percent"],
            "water_low": bool(r["water_low"]),
            "pump_on": bool(r["pump_on"]),
            "action": r["action"],
            "note": r["note"],
        }
        for r in rows
    ]
    total_pages = max(1, (total + limit - 1) // limit)
    return {
        "items": items,
        "page": page,
        "limit": limit,
        "total": total,
        "total_pages": total_pages,
    }


# ================= 7. ENDPOINT GIAO TIẾP VỚI ESP32-CAM =================
@app.post("/api/device/register")
def register_device(payload: RegisterPayload):
    global device_ip
    device_ip = payload.ip.strip()
    latest_state["device_ip"] = device_ip
    print(f"[ESP32] Da dang ky IP: {device_ip}")
    return {"status": "ok", "ip": device_ip, "server_epoch": int(time.time())}


@app.post("/api/analyze")
def analyze_from_esp32(
    soil_dry: int = Form(...),
    soil_percent: Optional[int] = Form(None),
    water_distance_cm: float = Form(-1.0),
    water_percent: int = Form(-1),
    water_low: int = Form(0),
    pump_on: int = Form(0),
    recorded_at: Optional[str] = Form(None),
    is_offline_sync: int = Form(0),
    image: UploadFile = File(...),
):
    img_bytes = image.file.read()
    is_sync = bool(is_offline_sync)
    image_url = save_image_bytes(img_bytes, update_latest=not is_sync)
    stage, confidence = predict_stage(img_bytes)
    target_moisture = get_target_moisture(stage)

    is_dry = bool(soil_dry)
    soil_pct = soil_percent if soil_percent is not None else (35 if is_dry else 80)
    is_water_low = bool(water_low) or water_percent < 0 or water_percent <= 15
    ts = recorded_at.strip() if (recorded_at and recorded_at.strip()) else now_str()

    if is_water_low:
        action = "PERIODIC_CHECK_LOW_WATER"
    elif soil_pct < target_moisture:
        action = "WATER_NOW"
    else:
        action = "NO_WATER"

    record = {
        "timestamp": ts,
        "image_url": image_url,
        "stage": stage,
        "confidence": confidence,
        "target_moisture": target_moisture,
        "soil_dry": is_dry,
        "soil_percent": soil_pct,
        "water_distance_cm": water_distance_cm,
        "water_percent": water_percent,
        "water_low": is_water_low,
        "pump_on": bool(pump_on) if is_sync else (True if action == "WATER_NOW" else bool(pump_on)),
        "action": action,
    }

    if is_sync:
        insert_history({**record, "note": "Đồng bộ dữ liệu định kỳ lúc mất mạng"}, "synced_report")
        print(f"[OFFLINE SYNC] Da luu ban ghi cu luc {ts} | stage={stage}")
        return {
            "stage": stage,
            "confidence": confidence,
            "target_moisture": target_moisture,
            "action": "SYNCED",
        }

    latest_state.update(record)
    insert_history({**record, "note": "Báo cáo định kỳ từ ESP32-CAM"}, "report")
    return {
        "stage": stage,
        "confidence": confidence,
        "target_moisture": target_moisture,
        "action": action,
    }


@app.post("/api/device/alert")
def receive_water_alert(payload: AlertPayload):
    ts = now_str()
    latest_state.update(
        {
            "timestamp": ts,
            "water_distance_cm": payload.water_distance_cm,
            "water_percent": payload.water_percent,
            "water_low": True,
            "pump_on": payload.pump_on,
            "action": payload.reason,
        }
    )
    insert_history({**latest_state, "note": payload.message or "Cảnh báo cạn nước"}, "device_alert")
    print(f"[ALERT] {payload.reason} | Nuoc: {payload.water_percent}%")
    return {"status": "ok"}


@app.post("/api/device/watering-done")
def receive_watering_done(payload: WateringDonePayload):
    ts = now_str()
    stage = (payload.stage or latest_state["stage"] or "unknown").lower()
    target_moisture = payload.target_moisture or get_target_moisture(stage)
    water_low = payload.water_percent < 0 or payload.water_percent <= 15

    latest_state.update(
        {
            "timestamp": ts,
            "stage": stage,
            "target_moisture": target_moisture,
            "soil_dry": payload.soil_dry,
            "soil_percent": payload.soil_percent,
            "water_distance_cm": payload.water_distance_cm,
            "water_percent": payload.water_percent,
            "water_low": water_low,
            "pump_on": False,
            "auto_locked": payload.auto_locked,
            "action": payload.reason,
        }
    )
    insert_history(
        {
            **latest_state,
            "note": f"Hoàn tất tưới ({payload.mode}, {payload.cycles_done} nhịp)",
        }, "watering_done"
    )
    print(f"[WATERING DONE] mode={payload.mode} | reason={payload.reason} | cycles={payload.cycles_done}")
    return {"status": "ok"}


# ================= 8. ENDPOINT ĐIỀU KHIỂN TỪ WEB DASHBOARD =================
@app.post("/api/control/check")
def control_check_now():
    ip = require_device_ip()
    try:
        img_res = requests.get(f"http://{ip}/capture", timeout=10)
        img_res.raise_for_status()
        sensor_res = requests.get(f"http://{ip}/sensors", timeout=6)
        sensor_res.raise_for_status()
        sensors = sensor_res.json()
    except Exception as e:
        raise HTTPException(status_code=502, detail=f"Không đọc được dữ liệu từ ESP32-CAM: {e}")

    image_url = save_image_bytes(img_res.content)
    stage, confidence = predict_stage(img_res.content)
    target_moisture = get_target_moisture(stage)
    sync_stage_to_esp32(stage)

    soil_dry = bool(sensors.get("soil_dry", False))
    soil_pct = int(sensors.get("soil_percent", 35 if soil_dry else 80))
    water_dist = float(sensors.get("water_distance_cm", -1.0))
    water_pct = int(sensors.get("water_percent", -1))
    water_low = bool(sensors.get("water_low", water_pct < 0 or water_pct <= 15))
    pump_on = bool(sensors.get("pump_on", False))

    action = "PERIODIC_CHECK_LOW_WATER" if water_low else ("NO_WATER" if soil_pct >= target_moisture else "WATER_NOW")

    if action == "WATER_NOW" and not pump_on:
        try:
            auto_res = requests.post(f"http://{ip}/pump/auto", timeout=4)
            if auto_res.ok and auto_res.json().get("pump_on"):
                pump_on = True
        except Exception as e:
            print(f"[ESP32] Khong kich hoat duoc tuoi tu dong: {e}")

    ts = now_str()

    latest_state.update(
        {
            "timestamp": ts,
            "image_url": image_url,
            "stage": stage,
            "confidence": confidence,
            "target_moisture": target_moisture,
            "soil_dry": soil_dry,
            "soil_percent": soil_pct,
            "water_distance_cm": water_dist,
            "water_percent": water_pct,
            "water_low": water_low,
            "pump_on": pump_on,
            "auto_locked": bool(sensors.get("auto_locked", False)),
            "action": action,
        }
    )
    insert_history({**latest_state, "note": "Kiểm tra thủ công từ Dashboard"}, "manual_check")
    return latest_state


@app.post("/api/control/pump/on")
def control_pump_on():
    ip = require_device_ip()
    try:
        res = requests.post(f"http://{ip}/pump/on", timeout=6)
        data = res.json()
    except Exception as e:
        raise HTTPException(status_code=502, detail=f"Không gửi được lệnh bật bơm tới ESP32-CAM: {e}")

    if res.status_code >= 400:
        raise HTTPException(status_code=400, detail=data.get("error", "Không thể bật máy bơm"))

    latest_state.update(
        {
            "timestamp": now_str(),
            "pump_on": True,
            "action": "MANUAL_ON",
            "soil_percent": data.get("soil_percent", latest_state["soil_percent"]),
            "stage": data.get("stage", latest_state["stage"]),
            "target_moisture": data.get("target_moisture", latest_state["target_moisture"]),
        }
    )
    return data


@app.post("/api/control/pump/off")
def control_pump_off():
    ip = require_device_ip()
    try:
        res = requests.post(f"http://{ip}/pump/off", timeout=6)
        data = res.json()
    except Exception as e:
        raise HTTPException(status_code=502, detail=f"Không gửi được lệnh tắt bơm tới ESP32-CAM: {e}")

    soil_dry = bool(data.get("soil_dry", latest_state["soil_dry"]))
    soil_pct = int(data.get("soil_percent", latest_state["soil_percent"]))
    water_dist = float(data.get("water_distance_cm", latest_state["water_distance_cm"]))
    water_pct = int(data.get("water_percent", latest_state["water_percent"]))

    latest_state.update(
        {
            "timestamp": now_str(),
            "stage": data.get("stage", latest_state["stage"]),
            "target_moisture": data.get("target_moisture", latest_state["target_moisture"]),
            "soil_dry": soil_dry,
            "soil_percent": soil_pct,
            "water_distance_cm": water_dist,
            "water_percent": water_pct,
            "water_low": water_pct < 0 or water_pct <= 15,
            "pump_on": False,
            "auto_locked": bool(data.get("auto_locked", latest_state["auto_locked"])),
            "action": data.get("reason", "MANUAL_USER_STOP"),
        }
    )
    insert_history({**latest_state, "note": "Tắt bơm thủ công từ Dashboard"}, "measurement")
    return data


@app.post("/api/control/replace-image")
def control_replace_image(image: UploadFile = File(...)):
    img_bytes = image.file.read()
    if not img_bytes:
        raise HTTPException(status_code=400, detail="File ảnh rỗng")

    image_url = save_image_bytes(img_bytes)
    stage, confidence = predict_stage(img_bytes)
    target_moisture = get_target_moisture(stage)

    sync_stage_to_esp32(stage)

    updated = update_latest_history_image(
        image_url=image_url,
        stage=stage,
        confidence=confidence,
        target_moisture=target_moisture,
    )

    latest_state.update(
        {
            "image_url": image_url,
            "stage": stage,
            "confidence": confidence,
            "target_moisture": target_moisture,
        }
    )

    if not updated:
        latest_state["timestamp"] = now_str()
        latest_state["action"] = "NO_WATER"
        insert_history({**latest_state, "note": "Thay ảnh demo thủ công từ Dashboard"})

    return {
        "stage": stage,
        "confidence": confidence,
        "target_moisture": target_moisture,
        "image_url": image_url,
        "overwritten": updated,
    }


if __name__ == "__main__":
    uvicorn.run(app, host="0.0.0.0", port=3000, access_log=False)
