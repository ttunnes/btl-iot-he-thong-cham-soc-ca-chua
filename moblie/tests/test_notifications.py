"""Exercise the real FastAPI routes in a temporary garden, without touching a pump."""
import importlib.util
import io
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

from fastapi.testclient import TestClient
from PIL import Image

APP = Path(__file__).resolve().parents[2] / "app"


class NotificationFlow(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        for name in ("main.py", "mobile_events.py", "index.html"):
            shutil.copy(APP / name, self.root / name)
        spec = importlib.util.spec_from_file_location("garden_test", self.root / "main.py")
        self.server = importlib.util.module_from_spec(spec)
        with patch.object(sys, "path", [str(self.root), *sys.path]):
            prior_tf = sys.modules.get("tensorflow")
            sys.modules["tensorflow"] = None
            try:
                spec.loader.exec_module(self.server)
            finally:
                if prior_tf is None:
                    del sys.modules["tensorflow"]
                else:
                    sys.modules["tensorflow"] = prior_tf
        self.http = TestClient(self.server.app)
        self.addCleanup(self.http.close)
        self.feed = "/api/mobile/events"
        self.start = self.http.get(self.feed).json()
        img = io.BytesIO()
        Image.new("RGB", (2, 2)).save(img, format="JPEG")
        self.photo = img.getvalue()

    def since(self, checkpoint):
        result = self.http.get(self.feed, params={k: checkpoint[src] for k, src in
                                                (("after", "cursor"), ("generation", "generation"))})
        result.raise_for_status()
        return result.json()

    def report(self, percent, sync=False):
        response = self.http.post("/api/analyze", files={"image": ("cam.jpg", self.photo, "image/jpeg")},
                                  data={"water_percent": percent, "water_distance_cm": 33 if percent >= 0 else -1,
                                        "soil_dry": 0, "is_offline_sync": int(sync)})
        response.raise_for_status()

    def alert(self, pct):
        self.http.post("/api/device/alert", json={"water_percent": pct,
                        "water_distance_cm": 33 if pct >= 0 else -1}).raise_for_status()

    def test_threshold_duplicate_and_recovery(self):
        self.report(16)
        self.report(15)
        self.alert(15)
        self.alert(-1)
        self.alert(12)
        data = self.since(self.start)
        self.assertEqual([(e["kind"], e["water_alert"]) for e in data["items"]],
                         [("report", 0), ("report", 1)])
        self.assertEqual(data["active_alert_id"], data["items"][1]["id"])
        self.assertEqual(len(self.http.get(self.feed).json()["items"]), 1)
        self.report(58)
        self.assertIsNone(self.since(self.start)["active_alert_id"])
        self.assertFalse(self.http.get(self.feed).json()["items"])
        self.alert(0)
        again = self.since(data)
        self.assertEqual(again["active_alert_id"], again["items"][-1]["id"])
        self.assertTrue(again["items"][-1]["water_alert"])
        self.assertEqual(self.since(again)["items"], [])

    def test_invalid_offline_and_manual_changes(self):
        self.report(-1)
        self.alert(-1)
        self.report(0, sync=True)
        self.http.post("/api/control/replace-image",
                       files={"image": ("upload.jpg", self.photo, "image/jpeg")}).raise_for_status()
        data = self.since(self.start)
        self.assertEqual([(r["kind"], r["water_percent"], r["water_alert"]) for r in data["items"]],
                         [("report", -1, 0), ("synced_report", 0, 0)])
        self.assertIsNone(data["active_alert_id"])

    def test_restart_and_pagination(self):
        record = dict(water_percent=60, water_distance_cm=21, timestamp="2026-01-01 10:00:00")
        with self.server.get_db_conn() as conn:
            for _ in range(103):
                self.server.mobile_events.record_sample(conn, record, "report")
        self.server.init_db()
        first = self.since(self.start)
        self.assertEqual(len(first["items"]), 100)
        self.assertTrue(first["has_more"])
        second = self.since(first)
        self.assertEqual(len(second["items"]), 3)
        self.assertFalse(second["has_more"])
        reset = self.since({"cursor": 4, "generation": "old"})
        self.assertTrue(reset["bootstrap"])
        self.assertEqual(reset["cursor"], second["cursor"])

    def test_dashboard_and_history_use_same_server(self):
        self.assertIn("window.location.origin", self.http.get("/").text)
        self.report(70)
        self.assertEqual(self.http.get("/api/status").json()["water_percent"], 70)
        row = self.http.get("/api/history").json()["items"][0]
        self.assertEqual(self.http.get(row["image_url"]).content, self.photo)

    def test_native_dashboard_works_with_notifications_off(self):
        self.http.post("/api/device/register", json={"ip": "127.0.0.1"}).raise_for_status()
        sensors = {"water_percent": 48, "water_distance_cm": 25, "soil_percent": 63,
                   "soil_dry": False, "pump_on": False}
        esp = Mock(status_code=200)
        esp.json.return_value = sensors
        capture = Mock(content=self.photo)
        with patch.object(self.server.requests, "get", side_effect=[capture, esp]), \
                patch.object(self.server.requests, "post", return_value=esp), \
                patch.object(self.server, "predict_stage", return_value=("flowering", 91.2)):
            checked = self.http.post("/api/control/check")
            checked.raise_for_status()
            self.assertEqual(checked.json()["target_moisture"], 70)
            self.http.post("/api/control/pump/on").raise_for_status()
            self.assertTrue(self.http.get("/api/status").json()["pump_on"])
            self.http.post("/api/control/pump/off").raise_for_status()
            self.assertFalse(self.http.get("/api/status").json()["pump_on"])
            uploaded = self.http.post("/api/control/replace-image",
                                      files={"image": ("garden-photo", self.photo, "image/jpeg")})
            uploaded.raise_for_status()
            self.assertEqual(uploaded.json()["stage"], "flowering")
            status = self.http.get("/api/status").json()
            self.assertEqual(self.http.get(status["image_url"]).content, self.photo)
            first = self.http.get("/api/history?page=1&limit=1").json()
            second = self.http.get("/api/history?page=2&limit=1").json()
            self.assertEqual(first["total_pages"], 2)
            self.assertNotEqual(first["items"][0]["id"], second["items"][0]["id"])
            self.assertEqual(self.since(self.start)["items"], [])


if __name__ == "__main__":
    unittest.main()
