"""Run from any directory on Windows with Pino, Go, GCC, FTLC and strip installed."""

import ctypes
import http.client
import json
import os
from pathlib import Path
import socket
from statistics import median
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
HOST = "127.0.0.1"
SERVERS = ["Pino-GCC", "Pino-FTLC", "Go"]
TEXT = "text/plain; charset=utf-8"


def build(name, directory):
    exe = directory / (name + ".exe")
    if name.startswith("Pino"):
        cc, opt = ("gcc", "high") if name == "Pino-GCC" else ("ftlc", "medium")
        cmd = ["pino", "build", "pino/main.pino", "--cc", cc, "--opt", opt, "--unity"]
        cwd = HERE
    else:
        cmd = ["go", "build", "-ldflags=-s -w"]
        cwd = HERE / name.lower()
    start = time.perf_counter()
    subprocess.run([*cmd, "-o", exe], cwd=cwd, check=True, stdin=subprocess.DEVNULL)
    if name.startswith("Pino"):
        subprocess.run(["strip", exe], check=True, stdin=subprocess.DEVNULL)
    return exe, (time.perf_counter() - start) * 1000, exe.stat().st_size / 1024


def peak_mb(process):
    # PROCESS_MEMORY_COUNTERS, including the OS high-water mark since startup.
    class Counters(ctypes.Structure):
        _fields_ = [("size", ctypes.c_uint32), ("faults", ctypes.c_uint32),
                    ("peak", ctypes.c_size_t), ("rest", ctypes.c_size_t * 7)]

    counters = Counters()
    counters.size = ctypes.sizeof(counters)
    if not ctypes.windll.psapi.GetProcessMemoryInfo(
        ctypes.c_void_p(int(process._handle)), ctypes.byref(counters), counters.size
    ):
        raise ctypes.WinError()
    return counters.peak / 1024**2


def verify(port, process):
    deadline = time.monotonic() + 5
    conn = http.client.HTTPConnection(HOST, port, timeout=3)
    while True:
        if process.poll() is not None:
            raise RuntimeError(f"Server exited with {process.returncode}")
        try:
            conn.connect()
            break
        except ConnectionRefusedError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.05)
    try:
        def probe(body, status, expected, store="shop", mime=TEXT):
            if body is None:
                conn.request("GET", "/text")
            else:
                conn.request("POST", "/api/v1/receipts/" + store, body,
                             {"Content-Type": "application/json"})
            response = conn.getresponse()
            actual = response.status, response.getheader("Content-Type"), response.read()
            if (actual != (status, mime, expected.encode()) or response.will_close
                    or response.getheader("Connection") != "keep-alive"
                    or response.getheader("Content-Length") != str(len(expected.encode()))):
                raise RuntimeError(f"Unexpected response for {body!r}: {actual!r}")

        probe(None, 200, "ok")
        probe('{"amountCents":1250}', 201,
              '{"store":"shop","amountCents":1250,"taxCents":100,"totalCents":1350}',
              mime="application/json")
        probe('{"amountCents":123}', 201,
              '{"store":"west end","amountCents":123,"taxCents":9,"totalCents":132}',
              "west%20end", "application/json")
        for invalid in ["{", "{}", '{"amountCents":null}', '{"amountCents":"1"}']:
            probe(invalid, 400, "Invalid payment.")
        for amount in [0, -1]:
            probe(json.dumps({"amountCents": amount}), 422, "Expected a positive amount.")
    finally:
        conn.close()


def run_round(exe, driver):
    with socket.socket() as sock:
        sock.bind((HOST, 0))
        port = sock.getsockname()[1]
    with subprocess.Popen([exe, "--port", str(port)], stdin=subprocess.DEVNULL,
                          env=dict(os.environ, GOMAXPROCS="4")) as process:
        try:
            verify(port, process)
            metrics = {}
            for method in ["GET", "POST"]:
                output = subprocess.check_output([driver, f"{HOST}:{port}", method],
                                                 stdin=subprocess.DEVNULL, timeout=40)
                metrics[method] = json.loads(output)
                if not 0 < metrics[method]["p50"] <= metrics[method]["p99"]:
                    raise RuntimeError(f"Invalid latency measurements: {metrics[method]}")
            metrics["peak"] = peak_mb(process)
            return metrics
        finally:
            process.kill()
            process.wait()


def main():
    with tempfile.TemporaryDirectory(prefix="rest-vs-go-") as tmp:
        driver, _, _ = build("loadgen", Path(tmp))
        builds = {name: build(name, Path(tmp)) for name in SERVERS}
        results = {name: [] for name in SERVERS}
        for i in range(3):
            for name in SERVERS[i:] + SERVERS[:i]:
                print(f"Round {i + 1}: {name}", flush=True)
                results[name].append(run_round(builds[name][0], driver))

    print("All checks passed. 0 HTTP errors.")
    print("| Server | Build ms | KB | Peak MB | GET RPS | p50 ms | p99 ms | POST RPS | p50 ms | p99 ms |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for name, runs in results.items():
        _, ms, kb = builds[name]
        peak = max(run["peak"] for run in runs)
        row = [name, f"{ms:.0f}", f"{kb:.1f}", f"{peak:.2f}"]
        for method in ["GET", "POST"]:
            for key in ["rps", "p50", "p99"]:
                value = median(run[method][key] for run in runs)
                row.append(f"{value:,.0f}" if key == "rps" else f"{value:.4f}")
        print("| " + " | ".join(row) + " |")


if __name__ == "__main__":
    main()
