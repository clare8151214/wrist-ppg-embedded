"""External SQI stress test on WRIST 1.0.0, separated from board participants."""
from collections import Counter
from pathlib import Path
import argparse
import subprocess
import numpy as np
import wfdb
from scipy.stats import binomtest
from score import assess, write, save
from fetch_wrist import fetch


def replay(name, root, exe):
    path=str(root/name)
    rec=wfdb.rdrecord(path)
    ann=wfdb.rdann(path,"atr")
    rr=np.asarray([s/rec.fs for s,c in zip(ann.sample,ann.symbol) if c=="N"])
    if rec.fs != 256 or np.any(np.diff(rr)<=0):
        raise ValueError(name)
    columns=["wrist_ppg"]+["wrist_low_noise_accelerometer_"+x for x in "xyz"]
    values=rec.p_signal[:,[rec.sig_name.index(k) for k in columns]+[-1]]
    # The last field is a clock in seconds wrapping every minute.
    data=values[np.all(np.isfinite(values),axis=1)]
    t=np.unwrap(data[:,-1]*np.pi/30)*30/np.pi
    t-=t[0]
    if np.any(np.diff(t)<=0) or abs(t[-1]-(len(values)-1)/rec.fs)>.1:
        raise ValueError("Clock mismatch "+name)
    times=np.arange(0,t[-1],.01)
    ppg=np.interp(times,t,data[:,0])
    lo,hi=np.percentile(ppg,[5,95])
    # Fixed optical operating point, not a calibration of the original sensor.
    adc=np.rint(120000+(ppg-(lo+hi)/2)*1200/(hi-lo)).clip(0,262143).astype(int)
    accel=np.array([np.interp(times[::2],t,col) for col in data[:,1:4].T]).T
    delta=np.linalg.norm(np.diff(accel,axis=0,prepend=accel[:1]),axis=1)/9.80665
    active=np.zeros(len(times),dtype=int)
    for i in np.where(delta>.12)[0]:
        active[2*i:2*i+50]=1
    lines="".join(f"{i*10000} 0 {x} {a} 1\n" for i,(x,a) in enumerate(zip(adc,active)))
    result=subprocess.run([str(exe.resolve()),"replay"],input=lines,text=True,
                          stdout=subprocess.PIPE,check=True)
    rows=[]
    gaps=np.where(np.diff(t)>.05)[0]
    for line in result.stdout.splitlines():
        ts, state, bpm, periodicity, alert, candidate, rms,*features=line.split(",")
        # Exclude mid-block transitions of the three-second alert bit.
        if (int(ts)//10000+1)%100 or state=="WARMUP":
            continue
        stop=int(ts)/1e6+.01
        start=stop-6
        peaks=rr[(rr>=start)&(rr<stop)]
        if len(peaks)<2 or ((t[gaps+1]>start)&(t[gaps]<stop)).any():
            continue
        ref=float(60*(len(peaks)-1)/(peaks[-1]-peaks[0]))
        idx=int(ts)//10000+1
        motion=bool(active[idx-100:idx].sum()>=10)
        rows.append(dict(subject=name.split("_")[0],record=name,activity=name.split("_",1)[1],
                         time_s=round(stop,2),state=state,reference=ref,bpm=float(bpm) or None,
                         candidate=float(candidate) or None,motion=motion,periodicity=float(periodicity)))
        if features:
            if len(features)!=11:
                raise ValueError("Unexpected SQI feature count")
            rows[-1].update(dict(zip(["eligible_ml"]+["x"+str(i) for i in range(10)],map(int,features))))
    return rows


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("data",type=Path)
    p.add_argument("exe",type=Path)
    p.add_argument("out",type=Path)
    args=p.parse_args()
    fetch(args.data)
    args.out.mkdir(parents=True,exist_ok=True)
    rows=[]
    names=(args.data/"RECORDS").read_text().splitlines()
    for name in names:
        batch=replay(name,args.data,args.exe)
        if not batch:
            raise ValueError("No paired intervals for "+name)
        rows.extend(batch)
    def group(key):
        return [{key:g,**assess([r for r in rows if r[key]==g])} for g in sorted({r[key] for r in rows})]
    subjects=group("subject")
    comparisons=[r for r in subjects if r["valid_mae_bpm"] is not None and r["rejected_mae_bpm"] is not None
                 and r["valid_mae_bpm"]!=r["rejected_mae_bpm"]]
    wins=sum(r["valid_mae_bpm"]<r["rejected_mae_bpm"] for r in comparisons)
    result=dict(source="https://physionet.org/content/wrist/1.0.0/", records=len(names),
                subjects=len(subjects),summary=assess(rows),states=dict(Counter(r["state"] for r in rows)),
                paired_subjects=len(comparisons),subjects_with_smaller_valid_mae=wins,
                sign_test_two_sided=binomtest(wins,len(comparisons)).pvalue if comparisons else None)
    write(args.out/"external_windows.csv",rows)
    write(args.out/"external_participants.csv",subjects)
    write(args.out/"external_activities.csv",group("activity"))
    write(args.out/"external_records.csv",group("record"))
    save(args.out/"external.json",result)
    print(result)


if __name__=="__main__":
    main()
