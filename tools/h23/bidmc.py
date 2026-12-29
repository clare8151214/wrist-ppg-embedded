"""Auxiliary fingertip check using monitor HR and normalized PLETH, never a wrist session."""
import argparse
import subprocess
from hashlib import sha256
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from score import assess, write, save

URL="https://physionet.org/files/bidmc/1.0.0/"


def run(root,exe,out,existing):
    root.mkdir(exist_ok=True,parents=True)
    def get(name,file):
        subprocess.run(["curl","-fsSL","--retry","3","--max-time","120",
                        URL+name,"-o",str(file)],check=True)
    check=root/"SHA256SUMS.txt"
    if not check.exists():
        get(check.name,check)
    sums={name:hash_ for hash_,name in (line.split() for line in check.read_text().splitlines())}
    def local(name):
        key="bidmc_csv/"+name
        path=root/name
        def valid(f):
            return f.is_file() and sha256(f.read_bytes()).hexdigest()==sums[key]
        if existing and valid(existing/name):
            return existing/name
        if not valid(path):
            get(key,path)
        if not valid(path):
            raise ValueError(name)
        return path
    def record(idx):
        stem=f"bidmc_{idx:02d}"
        def load(suffix,column):
            path=local(stem+suffix)
            with path.open(encoding="utf-8-sig") as stream:
                fields=[f.strip() for f in next(stream).split(",")]
            return np.genfromtxt(path,delimiter=",",skip_header=1,usecols=[0,fields.index(column)])
        ppg=load("_Signals.csv","PLETH")
        hr=load("_Numerics.csv","HR")
        if not np.all(np.isfinite(ppg)):
            raise ValueError("Missing optical data "+stem)
        if not np.all(np.diff(hr[:,0])>0) or not np.allclose(hr[:,0],np.round(hr[:,0])):
            raise ValueError("Irregular HR timeline "+stem)
        clock=dict(zip(hr[:,0].astype(int),hr[:,1]))
        t=np.arange(max(0,ppg[0,0]),min(ppg[-1,0],480),.01)
        pulse=np.interp(t,ppg[:,0],ppg[:,1])
        low,high=np.percentile(pulse,[5,95])
        if high<=low:
            raise ValueError(stem)
        adc=np.rint(120000+(pulse-(low+high)/2)*1200/(high-low)).clip(0,262143).astype(int)
        text="".join(f"{i*10000} 0 {x} 0 1\n" for i,x in enumerate(adc))
        result=subprocess.run([str(exe.resolve()),"replay"],input=text,text=True,
                              stdout=subprocess.PIPE,check=True)
        rows=[]
        for line in result.stdout.splitlines():
            ts,state,bpm,periodicity,_,candidate,_,*features=line.split(",")
            if (int(ts)//10000+1)%100 or state=="WARMUP":
                continue
            end=(int(ts)//10000+1)//100
            ref=np.array([clock.get(s,np.nan) for s in range(end-5,end+1)])
            if len(ref)==6 and np.all(np.isfinite(ref)) and np.all(ref>0):
                rows.append(dict(record=stem,time_s=end,state=state,periodicity=float(periodicity),
                                 bpm=float(bpm) or None,candidate=float(candidate) or None,
                                 reference=float(ref.mean())))
                if features:
                    if len(features)!=11:
                        raise ValueError("Unexpected SQI feature count")
                    rows[-1].update(dict(zip(["eligible_ml"]+["x"+str(i) for i in range(10)],map(int,features))))
        print(stem,len(rows),flush=True)
        return dict(record=stem,**assess(rows)),rows
    with ThreadPoolExecutor(3) as pool:
        jobs=[pool.submit(record,i) for i in range(1,54)]
    results=[job.result() for job in jobs]
    out.mkdir(exist_ok=True,parents=True)
    write(out/"bidmc_records.csv",[r[0] for r in results])
    write(out/"bidmc_windows.csv",[row for _,rows in results for row in rows])
    save(out/"bidmc.json",dict(records=len(results),source="https://physionet.org/content/bidmc/1.0.0/",
        summary=assess([row for _,rows in results for row in rows])))


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    for field in ("root","exe","out"):
        p.add_argument(field,type=Path)
    p.add_argument("--existing",type=Path)
    run(**vars(p.parse_args()))
