"""Capture integrated firmware evidence. Never replace the INT or SD hardware with a timer."""
import argparse
from collections import Counter
from datetime import datetime
import hashlib
import json
from pathlib import Path
import time

import serial
from scheduling_bench import read_line, wait_for
from ppg_viewer import METRIC_KEYS, PROCESS_KEYS, SCHEDULING_KEYS


MODES = {"inline": b"b", "queued-poll": b"p", "irq": b"i"}
LOADS = {"idle": None, "100ms": b"1", "300ms": b"3", "500ms": b"j", "cpu": b"c", "sd": b"d"}


def trial(port, path, mode, load, seconds, stress):
    metrics, queue, signal = {}, {}, {}
    reasons, bins = Counter(), {}
    observed_load_us, faults, gaps = [], [], []
    begun = ended = sent = pairs = imu = discontinuities = alerts = 0
    first = last = session = decision = None
    fresh_decisions = 0
    started = stopped = recovery = False
    next_load = 5
    with path.open("xb") as log:
        port.write(MODES[mode])
        deadline = time.monotonic() + seconds + 12
        while time.monotonic() < deadline:
            line = read_line(port, log)
            f = line.split(",")
            if line.startswith("# PPG_START"):
                expected = "wake=int" if mode == "irq" else "wake=poll"
                if expected not in line or ("logging=inline" in line) != (mode == "inline"):
                    raise RuntimeError(f"Wrong firmware or mode: {line}")
                started = True
                if stress:
                    port.write(b"e")
            elif line.startswith("# BENCH_RECOVERY"):
                recovery = True
            elif f[0] == "D":
                sid, seq, read_us, red, ir = map(int, f[1:])
                if not started or (session is not None and sid != session) or not (0 <= red <= 262143 and 0 <= ir <= 262143):
                    raise ValueError(line)
                session = sid
                if seq != pairs or (last is not None and read_us <= last):
                    discontinuities += 1
                if first is None:
                    first = read_us
                last = read_us
                pairs += 1
                elapsed = (last-first)/1e6
                if LOADS[load] and elapsed >= next_load and next_load < seconds-1:
                    port.write(LOADS[load])
                    sent += 1
                    next_load += 10
                if elapsed >= seconds and not stopped:
                    port.write(b"x")
                    stopped = True
            elif f[0] == "A":
                if len(f) == 4 and all(-32768 <= int(x) <= 32767 for x in f[1:]):
                    imu += 1
            elif f[0] in ("M", "Q", "T"):
                dest, keys = {"M": (metrics,METRIC_KEYS), "Q": (queue,SCHEDULING_KEYS), "T": (signal,PROCESS_KEYS)}[f[0]]
                if len(f) != len(keys)+1:
                    raise ValueError(line)
                dest.update(zip(keys,map(int,f[1:])))
            elif f[0] == "S":
                tick = int(f[2])
                if tick and tick != decision:
                    fresh_decisions += 1
                    reasons[f[3]] += 1
                    alerts += int(f[6])
                    decision = tick
            elif f[0] == "H":
                bins = dict(tuple(map(int,x.split(":"))) for x in f[2:])
            elif line.startswith("# LOG_STALL_BEGIN"):
                begun += 1
            elif line == "# LOG_STALL_END":
                ended += 1
            elif line.startswith("# LOAD_TIME"):
                observed_load_us.append(int(line.split("=")[1]))
            elif line.startswith("# SD_LOAD "):
                begun += 1
                observed_load_us.append(int(line.split()[2].split("=")[1]))
            elif line.startswith("# FIFO_GAP"):
                gaps.append(dict(item.split("=") for item in line.split()[2:]))
            elif line.startswith(("# ERROR","# SD_LOAD_ERROR","# I2C_FAIL")):
                faults.append(line)
            elif line.startswith("# MPU6050 sleep"):
                break
        else:
            raise TimeoutError(f"No terminal frame in {path}.")
    duration = (last-first)/1e6 if pairs > 1 else 0
    rate = (pairs-1)/duration if duration else 0
    consistent = bool(metrics and queue and signal and session and
                      session == metrics["session"] == queue["session"] == signal["session"] and
                      pairs == metrics["samples"] == signal["processed"] == sum(bins.values()))
    expected_loads = len(range(5, seconds-1, 10)) if LOADS[load] else 0
    observed = bool(consistent and stopped and duration >= seconds and imu >= duration*35
                    and fresh_decisions >= seconds*0.7 and rate >= 50 and not faults
                    and int(stress) == int(recovery) and sent == begun == ended == expected_loads
                    and not discontinuities and metrics["i2c_errors"] == 0
                    and (mode != "irq" or (signal["irq_wakes"] >= pairs*0.9 and not signal["irq_timeouts"])))
    lossless = (observed and not metrics["overflow_events"] and not metrics["lost_lower_bound"]
                and not signal["proc_drops"] and not queue["log_queue_drops"] and not gaps)
    accepted = lossless and signal["age_max_us"] < 320000 and duration >= 600
    return dict(mode=mode,load=load,requested_seconds=seconds,span_s=duration,hz=rate,
                acquisition_acceptance=accepted if not stress else None,
                observed=observed,lossless=lossless,pairs=pairs,imu=imu,sequence_errors=discontinuities,
                load_events=ended,load_us=observed_load_us,gaps=gaps,faults=faults,quality_decisions=reasons,
                alerts=alerts,metrics=metrics,logging=queue,processing=signal,age_bins_ms=bins,
                trace=path.name,sha256=hashlib.sha256(path.read_bytes()).hexdigest())


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--port",required=True)
    p.add_argument("--output",type=Path,required=True)
    p.add_argument("--modes",nargs="+",choices=MODES,default=["inline","irq"])
    p.add_argument("--loads",nargs="+",choices=LOADS,default=list(LOADS))
    p.add_argument("--acceptance",choices=["irq","queued-poll"],help="Also run uninterrupted 600 s first")
    p.add_argument("--repeats",type=int,default=3)
    p.add_argument("--seconds",type=int,default=120)
    args=p.parse_args()
    if args.seconds < 10 or args.repeats < 1:
        p.error("Use at least 10 seconds and one repetition")
    args.output.mkdir(parents=True,exist_ok=True)
    plan=[]
    if args.acceptance:
        plan.append(("acceptance",args.acceptance,"idle",600,False))
    for r in range(1,args.repeats+1):
        for load in args.loads:
            for mode in args.modes if r%2 else reversed(args.modes):
                plan.append((f"r{r}",mode,load,args.seconds,True))
    results_path = args.output/"results.json"
    results = json.loads(results_path.read_text()) if results_path.exists() else []
    with serial.Serial(port=None, baudrate=115200,timeout=0.2,write_timeout=2) as port:
        port.dtr=port.rts=False
        port.port=args.port
        port.open()
        with (args.output/"startup.log").open("ab") as log:
            port.rts=True
            time.sleep(0.12)
            port.reset_input_buffer()
            port.rts=False
            wait_for(port,log,"Commands s/v")
            port.write(b"v")
            wait_for(port,log,"link_result=PASS")
            wait_for(port,log,"=== END SENSOR LINK CHECK ===")
            if "sd" in args.loads:
                port.write(b"k")
                wait_for(port,log,"# SD_CAL",timeout=60)
                log.flush()
                if "worst_us=0" in (args.output/"startup.log").read_bytes().decode(errors="replace").split("# SD_CAL")[-1]:
                    raise RuntimeError("Real SD write calibration required")
        try:
            for rep,mode,load,seconds,stress in plan:
                path = args.output/f"{rep}-{mode}-{load}.log"
                prior = next((r for r in results if r["trace"] == path.name),None)
                if prior and prior["observed"] and (stress or prior.get("acquisition_acceptance")):
                    if prior["requested_seconds"] != seconds or not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != prior["sha256"]:
                        raise RuntimeError(f"Existing result differs from requested run or raw file: {path}")
                    continue
                if path.exists():
                    path.rename(path.with_suffix(f".incomplete-{datetime.now():%Y%m%d-%H%M%S}.log"))
                print(f"{datetime.now():%H:%M:%S} START {path.name} {seconds}s",flush=True)
                r=trial(port,path,mode,load,seconds,stress)
                results=[prev for prev in results if prev["trace"]!=path.name]+[r]
                tmp=results_path.with_suffix(".tmp")
                tmp.write_text(json.dumps(results,indent=2)+"\n",encoding="utf-8")
                tmp.replace(results_path)
                print(f"{datetime.now():%H:%M:%S} END {r['pairs']} pairs, observed={r['observed']}, "
                      f"lossless={r['lossless']}, faults={r['faults']}",flush=True)
                if not r["observed"] or (not stress and not r["acquisition_acceptance"]):
                    raise RuntimeError(f"Incomplete trial: {path}")
        finally:
            port.write(b"x")


if __name__ == "__main__":
    main()
