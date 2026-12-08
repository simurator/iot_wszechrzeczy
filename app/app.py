import csv
import io
import sqlite3
import threading
import time
from datetime import datetime
from pathlib import Path

import requests
from flask import Flask, Response, jsonify, render_template, request

# ========================= KONFIGURACJA =========================
ESP32_URL = "http://10.74.71.177"
POLL_INTERVAL = 2
REQUEST_TIMEOUT = 4
DB_FILE = Path(__file__).with_name("pomiary.db")

app = Flask(__name__)
lock = threading.Lock()
poller_started = False

latest_data = {
    "temperature": None,
    "humidity": None,
    "quality": None,
    "voc": None,
    "alarm": False,
    "wifi": False,
    "timestamp": None,
    "online": False,
    "last_seen": None,
    "error": "Oczekiwanie na pierwszy odczyt"
}


# ========================= BAZA DANYCH =========================
def connect_db():
    db = sqlite3.connect(DB_FILE, timeout=10)
    db.row_factory = sqlite3.Row
    return db


def init_db():
    with connect_db() as db:
        db.execute("""
            CREATE TABLE IF NOT EXISTS measurements (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                timestamp INTEGER NOT NULL,
                temperature REAL,
                humidity REAL,
                quality TEXT,
                voc INTEGER,
                alarm INTEGER NOT NULL DEFAULT 0
            )
        """)
        db.execute("""
            CREATE INDEX IF NOT EXISTS idx_measurements_timestamp
            ON measurements(timestamp)
        """)


def save_measurement(data):
    # Zapisujemy czas odbioru danych przez komputer.
    with connect_db() as db:
        db.execute("""
            INSERT INTO measurements
                (timestamp, temperature, humidity, quality, voc, alarm)
            VALUES (?, ?, ?, ?, ?, ?)
        """, (
            int(time.time()),
            data.get("temperature"),
            data.get("humidity"),
            data.get("quality"),
            data.get("voc"),
            1 if data.get("alarm") else 0
        ))


# ========================= KOMUNIKACJA Z ESP32 =========================
def poll_esp32():
    global latest_data
    url = f"{ESP32_URL}/data"

    while True:
        try:
            response = requests.get(
                url,
                timeout=REQUEST_TIMEOUT,
                headers={"Cache-Control": "no-cache"}
            )
            response.raise_for_status()
            payload = response.json()

            data = {
                "temperature": payload.get("temperature"),
                "humidity": payload.get("humidity"),
                "quality": payload.get("quality"),
                "voc": payload.get("voc"),
                "alarm": bool(payload.get("alarm", False)),
                "wifi": bool(payload.get("wifi", False)),
                "timestamp": payload.get("timestamp"),
                "online": True,
                "last_seen": int(time.time()),
                "error": None
            }

            with lock:
                latest_data = data.copy()

            save_measurement(data)

        except (requests.RequestException, ValueError) as error:
            print(f"[ESP32] Brak danych: {error}")
            with lock:
                latest_data["online"] = False
                latest_data["error"] = str(error)

        except sqlite3.Error as error:
            print(f"[SQLite] Błąd zapisu: {error}")

        time.sleep(POLL_INTERVAL)


def start_poller():
    global poller_started
    with lock:
        if poller_started:
            return
        poller_started = True

    threading.Thread(target=poll_esp32, daemon=True, name="esp32-poller").start()


# ========================= POMOCNICZE =========================
PERIODS = {
    "1h": 60 * 60,
    "6h": 6 * 60 * 60,
    "24h": 24 * 60 * 60,
    "7d": 7 * 24 * 60 * 60,
    "30d": 30 * 24 * 60 * 60,
    "all": None
}


def get_history(period="24h", limit=10000):
    seconds = PERIODS.get(period, PERIODS["24h"])
    query = """
        SELECT timestamp, temperature, humidity, quality, voc, alarm
        FROM measurements
    """
    params = []
    if seconds is not None:
        query += " WHERE timestamp >= ?"
        params.append(int(time.time()) - seconds)
    query += " ORDER BY timestamp DESC LIMIT ?"
    params.append(limit)

    with connect_db() as db:
        rows = db.execute(query, params).fetchall()

    # Dla wykresu zwracamy dane chronologicznie.
    return list(reversed(rows))


def serialize_rows(rows):
    result = []
    for row in rows:
        result.append({
            "timestamp": row["timestamp"],
            "time": datetime.fromtimestamp(row["timestamp"]).strftime("%d.%m.%Y %H:%M:%S"),
            "temperature": row["temperature"],
            "humidity": row["humidity"],
            "quality": row["quality"],
            "voc": row["voc"],
            "alarm": bool(row["alarm"])
        })
    return result


# ========================= STRONY I API =========================
@app.route("/")
def index():
    return render_template("index.html")


@app.route("/api/current")
def api_current():
    with lock:
        data = latest_data.copy()

    if data["last_seen"] and time.time() - data["last_seen"] > REQUEST_TIMEOUT * 2:
        data["online"] = False

    return jsonify(data)


@app.route("/api/history")
def api_history():
    period = request.args.get("period", "24h")
    if period not in PERIODS:
        period = "24h"

    try:
        rows = get_history(period)
        return jsonify(serialize_rows(rows))
    except sqlite3.Error as error:
        return jsonify({"error": str(error)}), 500


@app.route("/api/stats")
def api_stats():
    with connect_db() as db:
        row = db.execute("""
            SELECT COUNT(*) AS count,
                   MIN(timestamp) AS first_timestamp,
                   MAX(timestamp) AS last_timestamp
            FROM measurements
        """).fetchone()
    return jsonify(dict(row))


@app.route("/export/csv")
def export_csv():
    period = request.args.get("period", "24h")
    if period not in PERIODS:
        period = "24h"

    rows = get_history(period, limit=100000)
    output = io.StringIO()
    writer = csv.writer(output, delimiter=";")
    writer.writerow([
        "data_i_godzina", "temperatura_C", "wilgotnosc_pct",
        "jakosc_powietrza", "voc", "alarm"
    ])

    for row in rows:
        writer.writerow([
            datetime.fromtimestamp(row["timestamp"]).strftime("%Y-%m-%d %H:%M:%S"),
            row["temperature"],
            row["humidity"],
            row["quality"],
            row["voc"],
            "ALARM" if row["alarm"] else "OK"
        ])

    filename = f"pomiary_esp32_{period}.csv"
    return Response(
        output.getvalue(),
        mimetype="text/csv; charset=utf-8",
        headers={"Content-Disposition": f'attachment; filename="{filename}"'}
    )


if __name__ == "__main__":
    init_db()
    start_poller()

    print("AIR MONITOR: http://127.0.0.1:5000")
    print(f"Źródło danych: {ESP32_URL}/data")
    app.run(host="0.0.0.0", port=5000, debug=False, threaded=True)
