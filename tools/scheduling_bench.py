"""Compare inline and queued UART logging on one ESP32-S3, preserving each raw trace."""
import argparse
import json
import time
from datetime import datetime
from pathlib import Path

import serial

from ppg_viewer import METRIC_KEYS, SCHEDULING_KEYS


def read_line(port, log):
    raw = port.readline()
    if raw:
        log.write(raw)
    return raw.decode("ascii", errors="replace").strip()


def wait_for(port, log, marker, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if marker in read_line(port, log):
            return
    raise RuntimeError(f"Missing serial marker {marker!r}")


def run_trial(port, log, mode, stall, seconds):
    metrics, queue = {}, {}
    previous = None
    paired = imu = gaps = 0
    first_us = last_us = None
    error = None
    stall_sent = stop_sent = stall_began = stall_ended = False
    port.write(b"p" if mode == "queued" else b"b")
    wait_for(port, log, f"logging={mode}")
    deadline = time.monotonic() + seconds + 5
    while time.monotonic() < deadline:
        line = read_line(port, log)
        fields = line.split(",")
        if fields[0] == "D":
            seq, last_us = map(int, fields[2:4])
            if previous is None:
                first_us = last_us
                gaps += int(seq != 0)
            else:
                gaps += int(seq != previous + 1)
            previous = seq
            paired += 1
            if stall and not stall_sent and last_us >= 2_000_000:
                port.write(b"j")
                stall_sent = True
            if not stop_sent and last_us >= seconds * 1_000_000:
                port.write(b"x")
                stop_sent = True
        elif fields[0] == "A":
            imu += 1
        elif fields[0] in ("M", "Q"):
            names = METRIC_KEYS if fields[0] == "M" else SCHEDULING_KEYS
            if len(fields) != len(names) + 1:
                raise ValueError(f"Invalid metric frame: {line}")
            (metrics if fields[0] == "M" else queue).update(zip(names, map(int, fields[1:])))
        elif line.startswith("# LOG_STALL_BEGIN"):
            stall_began = True
        elif line == "# LOG_STALL_END":
            stall_ended = True
        elif line.startswith("# ERROR"):
            error = line
        elif line.startswith("# MPU6050 sleep"):
            break
    else:
        raise TimeoutError(f"{mode} did not finish, last error: {error}")
    if not metrics or not queue or queue["session"] != metrics["session"]:
        raise ValueError("Missing final device metrics")
    injected = stall_began and stall_ended
    outcome = "unexpected"
    clean = (gaps == 0 and paired == metrics["samples"] and imu > 0 and
             metrics["i2c_errors"] == 0 and queue["log_queue_drops"] == 0)
    if clean and injected == stall:
        if (not error and stop_sent and metrics["overflow_events"] == 0
                and metrics["lost_lower_bound"] == 0):
            outcome = "complete"
        elif (error == "# ERROR fifo_overflow_samples_lost" and metrics["overflow_events"] > 0
              and metrics["lost_lower_bound"] > 0):
            outcome = "fifo_overflow"
    hz = ((paired - 1) * 1e6 / (last_us - first_us)) if paired > 1 and last_us > first_us else None
    return dict(mode=mode, stall_ms=500 if stall else 0, outcome=outcome, error=error,
                paired=paired, imu=imu, sequence_discontinuities=gaps, hz=hz,
                stall_observed=injected, metrics=metrics, queue=queue)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--seconds", type=int, default=8, help="target duration per run (minimum 4)")
    parser.add_argument("--repeats", type=int, default=3)
    args = parser.parse_args()
    if args.seconds < 4 or args.repeats < 1:
        parser.error("Use at least 4 seconds and one repeat")
    root = Path(__file__).resolve().parents[1]
    directory = root / "logs" / datetime.now().strftime("scheduler-%Y%m%d-%H%M%S-%f")
    with serial.Serial(port=None, baudrate=115200, timeout=0.15, write_timeout=1) as port:
        port.dtr = port.rts = False
        port.port = args.port
        port.open()
        directory.mkdir(parents=True)
        print(directory, flush=True)
        with (directory / "startup.log").open("wb") as log:
            port.rts = True
            time.sleep(0.12)
            port.reset_input_buffer()
            port.rts = False
            wait_for(port, log, "Commands s/v")
            port.write(b"v")
            wait_for(port, log, "=== END SENSOR LINK CHECK ===")
        results = []
        try:
            for repeat in range(1, args.repeats + 1):
                modes = ("inline", "queued") if repeat % 2 else ("queued", "inline")
                for stall in (False, True):
                    for mode in modes:
                        name = f"{repeat}-{mode}-{500 if stall else 0}ms.log"
                        with (directory / name).open("wb") as log:
                            result = run_trial(port, log, mode, stall, args.seconds)
                        result.update(repeat=repeat, log=name)
                        results.append(result)
                        print(name, result["outcome"], result["queue"], flush=True)
                        (directory / "results.json").write_text(
                            json.dumps(results, indent=2) + "\n", encoding="utf-8")
        finally:
            port.write(b"x")
    return int(any(r["outcome"] == "unexpected" for r in results))


if __name__ == "__main__":
    raise SystemExit(main())
