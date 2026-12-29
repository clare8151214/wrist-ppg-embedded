"""Recheck completed runs against original UART bytes, package evidence and draw H1 comparisons."""
import argparse
import hashlib
import json
from pathlib import Path
from statistics import median
import zipfile

LOADS = ("idle", "100ms", "300ms", "500ms", "cpu", "sd")
MODES = ("inline", "queued-poll", "irq")
LABELS = {"inline":"Inline polling", "queued-poll":"Queued polling (4 wires)", "irq":"Queued INT"}


def verify(raw, row):
    if hashlib.sha256(raw).hexdigest() != row["sha256"]:
        raise ValueError(f"Trace SHA-256 differs: {row['trace']}")
    metrics = counters = proc = hist = banner = None
    first = last = old = None
    pairs = imu = gaps = alerts = errors = 0
    invalid_tick = None
    first_alert_delay = None
    for line in raw.decode("ascii").splitlines():
        f = line.split(",")
        if f[0] == "D":
            session,seq,us,red,ir = map(int,f[1:])
            assert seq==pairs and (last is None or last<us) and 0<=red<=262143 and 0<=ir<=262143
            first = us if first is None else first
            last=us
            pairs+=1
        elif f[0] == "A":
            assert len(f)==4 and all(-32768<=int(x)<=32767 for x in f[1:])
            imu+=1
        elif f[0] == "M": metrics=list(map(int,f[1:]))
        elif f[0] == "Q": counters=list(map(int,f[1:]))
        elif f[0] == "T": proc=list(map(int,f[1:]))
        elif f[0] == "H": hist={int(k):int(v) for k,v in (item.split(":") for item in f[2:])}
        elif f[0] == "S":
            tick=int(f[2])
            state=f[3]
            assert (state=="VALID") == (float(f[4])>0)
            if tick!=old:
                if state in {"VALID","WARMUP","IDLE"}: invalid_tick=None
                elif invalid_tick is None: invalid_tick=tick
                if int(f[6]):
                    assert invalid_tick is not None
                    alerts+=1
                    if first_alert_delay is None: first_alert_delay=(tick-invalid_tick)/1e6
                old=tick
        elif line.startswith("# PPG_START"):
            assert banner is None
            banner=line
        elif line.startswith("# FIFO_GAP"): gaps+=1
        elif line.startswith("# ERROR"): errors+=1
    assert banner and metrics and counters and proc and hist and last and first is not None
    assert session==metrics[0]==counters[0]==proc[0]
    assert pairs==row["pairs"]==metrics[1]==proc[3]==sum(hist.values())
    assert imu==row["imu"] and len(row["gaps"])==gaps==metrics[4]
    assert row["span_s"] == (last-first)/1e6
    assert abs(row["hz"]-(pairs-1)*1e6/(last-first)) < 1e-9
    assert row["processing"]["proc_drops"]==proc[4] and row["logging"]["log_queue_drops"]==counters[1]
    assert errors==0 and row["observed"]
    return dict(alert_frames=alerts,first_observed_alert_after_invalid_s=first_alert_delay,
                final_firmware_report_us=metrics[2],startup=banner)


def charts(rows, output):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    trials=[r for r in rows if r["trace"].startswith("r")]
    if not trials: return
    modes=[m for m in MODES if any(r["mode"]==m for r in trials)]
    loads=[l for l in LOADS if any(r["load"]==l for r in trials)]
    fig,(loss,age)=plt.subplots(2,1,figsize=(10,7.3),constrained_layout=True)
    colors=["#44628b","#128273","#a6572a"]
    width=.72/len(modes)
    for j,mode in enumerate(modes):
        for i,load in enumerate(loads):
            group=[r for r in trials if (r["mode"],r["load"])==(mode,load)]
            if not group: continue
            x=i+(j-(len(modes)-1)/2)*width
            loss.bar(x,sum(r["metrics"]["lost_lower_bound"] for r in group),
                     width=width*.9,color=colors[j],label=LABELS[mode] if i==0 else None)
            p=[median(r["processing"][k] for r in group)/1000 for k in
               ("age_p50_us","age_p95_us","age_p99_us","age_max_us")]
            age.vlines(x,p[0],p[-1],color=colors[j],lw=1.5)
            for v,marker in zip(p,("o","s","D","_")):
                age.scatter(x,v,color=colors[j],marker=marker,s=35,zorder=3)
    loss.set_title("FIFO losses observed by the hardware counter")
    loss.set_ylabel("Lost pairs, lower bound\n(sum across runs)")
    loss.legend(frameon=False)
    age.set_title("Sample age at processing entry | median of run statistics")
    age.set_ylabel("Estimated age (ms, log scale)")
    age.set_yscale("log")
    for label,marker in zip(("p50","p95","p99","max"),("o","s","D","_")):
        age.scatter([],[],marker=marker,color="#384654",label=label)
    age.legend(frameon=False,ncol=4)
    for ax in (loss,age):
        ax.set_xticks(range(len(loads)),loads)
        ax.grid(axis="y",alpha=.2)
        ax.set_axisbelow(True)
    fig.savefig(output/"h1-comparison.png",dpi=180)
    plt.close(fig)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source",type=Path)
    parser.add_argument("output",type=Path)
    parser.add_argument("--firmware-sha256",required=True)
    parser.add_argument("--firmware-commit",required=True)
    args=parser.parse_args()
    src,out=args.source,args.output
    rows=json.loads((src/"results.json").read_text(encoding="utf8"))
    out.mkdir(parents=True,exist_ok=True)
    audit={}
    archive=out/"uart-traces.zip"
    tmp=archive.with_suffix(".partial")
    with zipfile.ZipFile(tmp,"w",zipfile.ZIP_DEFLATED,compresslevel=7) as z:
        z.write(src/"startup.log","startup.log")
        for r in rows:
            raw=(src/r["trace"]).read_bytes()
            audit[r["trace"]]=verify(raw,r)
            z.writestr(r["trace"],raw)
    with zipfile.ZipFile(tmp) as z:
        assert z.testzip() is None
    tmp.replace(archive)
    conditions=dict(firmware_binary_sha256=args.firmware_sha256,firmware_git_commit=args.firmware_commit,
                    board="ESP32-S3-DevKitC-1",sensor_hz=100,led_pa="0x40",fifo_averaging=1,
                    age_method="FIFO order at 10 ms nominal intervals plus delay to processing entry; percentile bins ceil 1 ms; max observed in us",
                    raw_zip_sha256=hashlib.sha256(archive.read_bytes()).hexdigest(),runs=audit)
    (out/"manifest.json").write_text(json.dumps(conditions,indent=2)+"\n",encoding="utf8")
    (out/"results.json").write_bytes((src/"results.json").read_bytes())
    charts(rows,out)
    print(f"Verified {len(rows)} traces, {sum(r['pairs'] for r in rows)} optical pairs")

if __name__=="__main__": main()
