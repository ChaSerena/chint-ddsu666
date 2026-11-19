#!/usr/bin/env python3
"""Read-only DDSU666 Modbus gateway with a local web dashboard.

This uses only Python's standard library. It never sends Modbus function 0x10.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import sqlite3
import struct
import threading
import time
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any
from urllib.parse import parse_qs, urlsplit

try:
    import fcntl
    import termios
except ImportError:  # pragma: no cover - Windows needs a serial library instead
    fcntl = None
    termios = None


ROOT = Path(__file__).resolve().parent
INDEX = ROOT / "index.html"
DEFAULT_PORT = "/dev/cu.usbserial-A50285BI"
DEFAULT_ADDRESS = 3
DEFAULT_BAUD = 9600
MAX_HISTORY = 180
SAMPLE_COLUMNS = (
    "voltage", "current", "power_kw", "reactive_kvar", "pf", "frequency", "import_kwh", "export_kwh",
    "raw_code", "version", "clear_register", "protocol_raw", "address", "meter_type", "baud",
)


def modbus_crc(data: bytes) -> int:
    value = 0xFFFF
    for byte in data:
        value ^= byte
        for _ in range(8):
            value = (value >> 1) ^ 0xA001 if value & 1 else value >> 1
    return value


def with_crc(payload: bytes) -> bytes:
    crc = modbus_crc(payload)
    return payload + bytes((crc & 0xFF, crc >> 8))


def valid_frame(frame: bytes) -> bool:
    return len(frame) >= 5 and modbus_crc(frame[:-2]) == ((frame[-1] << 8) | frame[-2])


def request_frame(address: int, register: int, count: int) -> bytes:
    return with_crc(bytes((address, 0x03, register >> 8, register & 0xFF, count >> 8, count & 0xFF)))


def parse_span_seconds(text: str) -> float:
    """Accept 1-24h or 1-30d, the ranges exposed by the web page."""
    if len(text) < 2 or text[-1] not in ("h", "d"):
        raise ValueError("span 必须是 1-24h 或 1-30d")
    try:
        amount = int(text[:-1])
    except ValueError as exc:
        raise ValueError("span 必须是 1-24h 或 1-30d") from exc
    if text[-1] == "h" and 1 <= amount <= 24:
        return amount * 3600.0
    if text[-1] == "d" and 1 <= amount <= 30:
        return amount * 86400.0
    raise ValueError("span 必须是 1-24h 或 1-30d")


class MeterError(RuntimeError):
    pass


class SampleStore:
    """Small SQLite persistence layer; every connection is short-lived and thread-safe."""

    def __init__(self, path: str | Path, retention_days: float = 0):
        self.path = Path(path).expanduser().resolve()
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.retention_days = max(0.0, retention_days)
        self.lock = threading.Lock()
        self._init_schema()

    def _connect(self) -> sqlite3.Connection:
        connection = sqlite3.connect(self.path, timeout=10)
        connection.execute("PRAGMA journal_mode=WAL")
        connection.execute("PRAGMA synchronous=NORMAL")
        connection.execute("PRAGMA busy_timeout=10000")
        return connection

    def _init_schema(self) -> None:
        with self._connect() as connection:
            connection.execute(
                """CREATE TABLE IF NOT EXISTS samples (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    sampled_at REAL NOT NULL,
                    sampled_at_iso TEXT NOT NULL,
                    voltage REAL,
                    current REAL,
                    power_kw REAL,
                    reactive_kvar REAL,
                    pf REAL,
                    frequency REAL,
                    import_kwh REAL,
                    export_kwh REAL,
                    raw_code INTEGER,
                    version INTEGER,
                    clear_register INTEGER,
                    protocol_raw INTEGER,
                    address INTEGER,
                    meter_type INTEGER,
                    baud INTEGER
                )"""
            )
            connection.execute("CREATE INDEX IF NOT EXISTS idx_samples_sampled_at ON samples(sampled_at)")
        self.prune()

    def insert(self, sampled_at: float, sampled_at_iso: str, value: dict[str, Any]) -> None:
        columns = ("sampled_at", "sampled_at_iso", *SAMPLE_COLUMNS)
        values = [sampled_at, sampled_at_iso, *(value.get(column) for column in SAMPLE_COLUMNS)]
        placeholders = ",".join("?" for _ in columns)
        with self.lock, self._connect() as connection:
            connection.execute(
                f"INSERT INTO samples ({','.join(columns)}) VALUES ({placeholders})",
                values,
            )
        self.prune()

    def aggregate(self, span_seconds: float, buckets: int = MAX_HISTORY) -> list[dict[str, Any]]:
        """Average stored samples into at most ``buckets`` time bins."""
        span_seconds = max(3600.0, min(float(span_seconds), 30 * 86400.0))
        buckets = max(1, min(int(buckets), MAX_HISTORY))
        end = time.time()
        start = end - span_seconds
        bucket_width = span_seconds / buckets
        avg_columns = ",".join(f"AVG({column})" for column in SAMPLE_COLUMNS)
        with self._connect() as connection:
            rows = connection.execute(
                "SELECT CAST((sampled_at - ?) / ? AS INTEGER) AS bucket, " + avg_columns +
                " FROM samples WHERE sampled_at >= ? AND sampled_at <= ? "
                "GROUP BY bucket ORDER BY bucket",
                (start, bucket_width, start, end),
            ).fetchall()
        points = []
        for row in rows:
            bucket = int(row[0])
            point = dict(zip(SAMPLE_COLUMNS, row[1:]))
            point["t"] = start + (bucket + 0.5) * bucket_width
            points.append({"t": point.pop("t"), **point})
        return points

    def latest(self) -> tuple[dict[str, Any] | None, str | None]:
        with self._connect() as connection:
            row = connection.execute(
                "SELECT sampled_at_iso, " + ",".join(SAMPLE_COLUMNS) +
                " FROM samples ORDER BY sampled_at DESC LIMIT 1"
            ).fetchone()
        if row is None:
            return None, None
        return dict(zip(SAMPLE_COLUMNS, row[1:])), row[0]

    def count(self) -> int:
        with self._connect() as connection:
            return int(connection.execute("SELECT COUNT(*) FROM samples").fetchone()[0])

    def prune(self) -> None:
        if self.retention_days <= 0:
            return
        cutoff = time.time() - self.retention_days * 86400
        with self.lock, self._connect() as connection:
            connection.execute("DELETE FROM samples WHERE sampled_at < ?", (cutoff,))

    def close(self) -> None:
        # Connections are scoped to individual operations; nothing persistent to close.
        return


class MeterClient:
    def __init__(self, port: str, address: int, baud: int, word_swap: bool = False, demo: bool = False):
        self.port = port
        self.address = address
        self.baud = baud
        self.word_swap = word_swap
        self.demo = demo
        self.fd: int | None = None
        self.io_lock = threading.Lock()
        self.demo_tick = 0
        if not demo:
            if termios is None:
                raise RuntimeError("此脚本需要 POSIX 串口；Windows 请安装 pyserial 或使用 --demo")
            self.open()

    def open(self) -> None:
        assert termios is not None
        self.fd = os.open(self.port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        if fcntl is not None:
            try:
                fcntl.ioctl(self.fd, termios.TIOCEXCL)
            except OSError:
                pass
        # PTD02HW on macOS rejects tcsetattr/ioctl. The endpoint already reports 9600.
        try:
            current = termios.tcgetattr(self.fd)
            current[0] = 0
            current[1] = 0
            current[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            current[3] = 0
            current[4] = getattr(termios, "B9600")
            current[5] = getattr(termios, "B9600")
            current[6][termios.VMIN] = 0
            current[6][termios.VTIME] = 1
            try:
                termios.tcsetattr(self.fd, termios.TCSANOW, current)
            except OSError:
                pass
        except OSError:
            pass

    def close(self) -> None:
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def _exchange(self, packet: bytes, timeout: float = 0.7) -> bytes:
        if self.fd is None:
            raise MeterError("串口未打开")
        # Remove bytes left by a disconnected/reconnected adapter, without tcflush.
        while True:
            try:
                if not os.read(self.fd, 256):
                    break
            except BlockingIOError:
                break
        os.write(self.fd, packet)
        deadline = time.monotonic() + timeout
        received = bytearray()
        expected = None
        while time.monotonic() < deadline:
            try:
                chunk = os.read(self.fd, 256)
            except BlockingIOError:
                chunk = b""
            if chunk:
                received.extend(chunk)
                if len(received) >= 2 and received[1] & 0x80:
                    expected = 5
                elif len(received) >= 3 and received[1] == 0x03:
                    expected = 5 + received[2]
                if expected is not None and len(received) >= expected:
                    break
            time.sleep(0.003)
        result = bytes(received)
        if not result:
            raise MeterError("timeout")
        if not valid_frame(result):
            raise MeterError("CRC 或帧长度错误: " + result.hex(" "))
        if result[0] != packet[0]:
            raise MeterError("从站地址错误")
        if result[1] == (packet[1] | 0x80):
            raise MeterError(f"Modbus 异常码 {result[2]}")
        return result

    def read_registers(self, register: int, count: int) -> bytes:
        if self.demo:
            raise MeterError("demo mode")
        packet = request_frame(self.address, register, count)
        with self.io_lock:
            result = self._exchange(packet)
        expected = 5 + count * 2
        if len(result) != expected or result[1] != 0x03 or result[2] != count * 2:
            raise MeterError("读取应答长度错误")
        return result[3:-2]

    def read_word(self, register: int) -> int:
        return int.from_bytes(self.read_registers(register, 1), "big")

    def read_float(self, register: int) -> float:
        data = self.read_registers(register, 2)
        if self.word_swap:
            data = data[2:] + data[:2]
        value = struct.unpack(">f", data)[0]
        if not math.isfinite(value):
            raise MeterError(f"寄存器 0x{register:04X} 浮点值无效")
        return value

    def read_snapshot(self) -> dict[str, Any]:
        if self.demo:
            self.demo_tick += 1
            t = self.demo_tick / 5
            return {
                "voltage": 230 + 0.8 * math.sin(t),
                "current": 3.8 + 0.15 * math.sin(t * 0.7),
                "power_kw": 0.82 + 0.04 * math.sin(t * 0.9),
                "reactive_kvar": -0.16 + 0.02 * math.sin(t * 0.5),
                "pf": 0.94 + 0.01 * math.sin(t * 0.6),
                "frequency": 50 + 0.04 * math.sin(t * 0.4),
                "import_kwh": 274.8 + t / 360,
                "export_kwh": 274.8 + t / 360,
                "version": 103,
                "raw_code": 701,
                "protocol_raw": 5,
                "meter_type": 36,
                "clear_register": 0,
                "address": self.address,
                "baud": self.baud,
            }
        values: dict[str, Any] = {
            "raw_code": self.read_word(0x0000),
            "version": self.read_word(0x0001),
            "clear_register": self.read_word(0x0002),
            "protocol_raw": self.read_word(0x0005),
            "address": self.read_word(0x0006),
            "meter_type": self.read_word(0x000B),
            "baud_code": self.read_word(0x000C),
            "voltage": self.read_float(0x2000),
            "current": self.read_float(0x2002),
            "power_kw": self.read_float(0x2004),
            "reactive_kvar": self.read_float(0x2006),
            "pf": self.read_float(0x200A),
            "frequency": self.read_float(0x200E),
            "import_kwh": self.read_float(0x4000),
            "export_kwh": self.read_float(0x400A),
        }
        baud_codes = {0: 1200, 1: 2400, 2: 4800, 3: 9600}
        values["baud"] = baud_codes.get(values.pop("baud_code"), None)
        return values


class DashboardState:
    def __init__(self, client: MeterClient, store: SampleStore, interval: float, history_points: int):
        self.client = client
        self.store = store
        self.interval = interval
        self.history_points = max(1, min(history_points, MAX_HISTORY))
        self.lock = threading.Lock()
        self.snapshot, self.updated_at = self.store.latest()
        self.error = "等待新的读取" if self.snapshot else "等待第一次读取"
        self.running = True
        self.thread = threading.Thread(target=self._poll_loop, daemon=True)

    def start(self) -> None:
        self.thread.start()

    def _poll_loop(self) -> None:
        while self.running:
            started = time.monotonic()
            try:
                with self.lock:
                    value = self.client.read_snapshot()
                    now = datetime.now(timezone.utc)
                    self.store.insert(now.timestamp(), now.isoformat(timespec="seconds"), value)
                    self.snapshot = value
                    self.updated_at = now.isoformat(timespec="seconds")
                    self.error = ""
            except Exception as exc:  # keep dashboard alive through an unplugged adapter
                with self.lock:
                    self.error = str(exc)
            delay = max(0.05, self.interval - (time.monotonic() - started))
            time.sleep(delay)

    def payload(self, span_seconds: float) -> dict[str, Any]:
        with self.lock:
            snapshot = dict(self.snapshot) if self.snapshot else None
            error = self.error
            updated_at = self.updated_at
        history = self.store.aggregate(span_seconds, self.history_points)
        return {
            "ok": snapshot is not None and not error,
            "updated_at": updated_at,
            "error": error,
            "snapshot": snapshot,
            "history": history,
            "history_points": self.history_points,
            "stored_samples": self.store.count(),
            "database": str(self.store.path),
            "port": self.client.port,
            "demo": self.client.demo,
        }

    def stop(self) -> None:
        self.running = False
        self.client.close()
        self.store.close()


MEASUREMENTS = ("voltage", "current", "power_kw", "reactive_kvar", "pf", "frequency", "import_kwh", "export_kwh")


class Handler(BaseHTTPRequestHandler):
    state: DashboardState

    def do_GET(self) -> None:  # noqa: N802
        url = urlsplit(self.path)
        if url.path in ("/api/data", "/api/history"):
            query = parse_qs(url.query)
            span_text = query.get("span", ["1h"])[0].lower()
            try:
                span_seconds = parse_span_seconds(span_text)
            except ValueError:
                # BaseHTTPRequestHandler's error reason is latin-1 encoded.
                self.send_error(400, "invalid span; use 1-24h or 1-30d")
                return
            if url.path == "/api/data":
                payload = self.state.payload(span_seconds)
                payload["span"] = span_text
            else:
                payload = {
                    "history": self.state.store.aggregate(span_seconds, self.state.history_points),
                    "stored_samples": self.state.store.count(),
                    "database": str(self.state.store.path),
                    "span": span_text,
                }
            body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if self.path in ("/", "/index.html"):
            body = INDEX.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self.send_error(404)

    def log_message(self, fmt: str, *args: Any) -> None:
        print(f"[web] {self.address_string()} - {fmt % args}")


def main() -> None:
    parser = argparse.ArgumentParser(description="DDSU666 read-only web dashboard")
    parser.add_argument("--port", dest="serial_port", default=DEFAULT_PORT, help="RS485 串口设备路径")
    parser.add_argument("--address", type=int, default=DEFAULT_ADDRESS, help="Modbus 地址，默认 3")
    parser.add_argument("--baud", type=int, default=DEFAULT_BAUD, help="波特率，默认 9600")
    parser.add_argument("--listen", default="127.0.0.1", help="网页监听地址，默认仅本机")
    parser.add_argument("--http-port", type=int, default=8080, help="网页端口")
    parser.add_argument("--interval", type=float, default=2.0, help="轮询间隔（秒）")
    parser.add_argument("--db", default=str(ROOT / "data" / "ddsu666.sqlite3"), help="SQLite 数据库文件")
    parser.add_argument("--history-points", type=int, default=MAX_HISTORY, help="网页返回的聚合点数，最大 180")
    parser.add_argument("--retention-days", type=float, default=0, help="自动保留天数，0 表示永久保留")
    parser.add_argument("--swap-float-words", action="store_true", help="交换 Modbus float 的两个 16 位字")
    parser.add_argument("--demo", action="store_true", help="不访问串口，使用演示数据测试网页")
    args = parser.parse_args()
    if not 1 <= args.address <= 247:
        parser.error("--address 必须为 1～247")
    if args.baud not in (1200, 2400, 4800, 9600):
        parser.error("--baud 必须是 1200/2400/4800/9600")
    if args.history_points < 1 or args.history_points > MAX_HISTORY:
        parser.error(f"--history-points 必须为 1～{MAX_HISTORY}")
    if args.retention_days < 0:
        parser.error("--retention-days 不能为负数")
    if not INDEX.exists():
        parser.error(f"找不到网页文件：{INDEX}")
    try:
        client = MeterClient(args.serial_port, args.address, args.baud, args.swap_float_words, args.demo)
        store = SampleStore(args.db, args.retention_days)
    except Exception as exc:
        parser.error(str(exc))
    state = DashboardState(client, store, args.interval, args.history_points)
    Handler.state = state
    server = ThreadingHTTPServer((args.listen, args.http_port), Handler)
    state.start()
    print(f"打开 http://{args.listen}:{args.http_port}")
    print(f"串口={args.serial_port} 地址={args.address} 波特率={args.baud} 8N1 只读模式={not args.demo}")
    print(f"数据库={store.path} 已保存={store.count()} 条")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        state.stop()
        server.server_close()


if __name__ == "__main__":
    main()
