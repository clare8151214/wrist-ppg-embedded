"""Shared H2 definitions. Missing estimates and missing references stay missing."""
from statistics import mean
from pathlib import Path
import csv
import math
import json

TOLERANCE = 5.0
TRANSIENT = {"SETTLING","WARMUP","IDLE"}


def average(xs):
    return mean(xs) if xs else None


def rate(a,b):
    return a/b if b else None


def save(path, obj):
    path = Path(path)
    path.parent.mkdir(parents=True,exist_ok=True)
    path.write_bytes((json.dumps(obj,indent=2,ensure_ascii=False,allow_nan=False)+"\n").encode())


def write(path, rows):
    if not rows:
        raise ValueError("No data: "+str(path))
    with Path(path).open("w", newline="",encoding="utf8") as f:
        writer = csv.DictWriter(f,fieldnames=list(rows[0]),lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def assess(rows):
    """One row per second. Report coverage over the full run and eligible seconds."""
    eligible = [r for r in rows if r["state"] not in TRANSIENT]
    valid = [r for r in eligible if r["state"]=="VALID"]
    paired = [r for r in eligible if r["reference"] is not None]
    good, rejected = [], []
    missing = motion = outliers = detected = 0
    for r in paired:
        ref = r["reference"]
        if not (math.isfinite(ref) and ref>0):
            raise ValueError("Invalid reference")
        accepted = r["state"]=="VALID"
        bpm = r["bpm"] if accepted else r["candidate"]
        if bpm is None:
            if accepted:
                raise ValueError("No estimate for a VALID window")
            missing += 1
            continue
        if not (math.isfinite(bpm) and bpm>0):
            raise ValueError("Invalid candidate")
        error = abs(bpm-ref)
        (good if accepted else rejected).append(error)
        if r.get("motion"):
            motion += 1
            if error>TOLERANCE:
                outliers += 1
                detected += int(not accepted)
    wrong = sum(e>TOLERANCE for e in good)
    rejected_wrong = sum(e>TOLERANCE for e in rejected)
    rejected_correct = len(rejected)-rejected_wrong
    return dict(windows=len(rows),eligible=len(eligible),valid=len(valid),
                coverage=rate(len(valid),len(eligible)),full_coverage=rate(len(valid),len(rows)),
                paired=len(paired),valid_paired=len(good),false_trust_n=wrong,
                false_trust_rate=rate(wrong,len(good)),valid_mae_bpm=average(good),
                accurate_valid=len(good)-wrong if good else None,
                rejected_candidates=len(rejected),rejected_without_candidate=missing,
                rejected_mae_bpm=average(rejected),error_candidates=wrong+rejected_wrong,
                errors_rejected=rejected_wrong,errors_rejected_rate=rate(rejected_wrong,wrong+rejected_wrong),
                accurate_rejected=rejected_correct,
                accurate_retention=rate(len(good)-wrong,len(good)-wrong+rejected_correct),
                motion_candidates=motion,
                motion_errors=outliers,motion_errors_rejected=detected,
                motion_error_rejection=rate(detected,outliers))

def participant_test(summaries):
    """Exact two-sided paired sign test with one vote per participant."""
    pairs = [(s["valid_mae_bpm"],s["rejected_mae_bpm"]) for s in summaries]
    pairs = [(a,b) for a,b in pairs if a is not None and b is not None and a!=b]
    wins = sum(a<b for a,b in pairs)
    n = len(pairs)
    tail = sum(math.comb(n,k) for k in range(min(wins,n-wins)+1))
    return dict(paired_subjects=n,subjects_with_smaller_valid_mae=wins,
                sign_test_two_sided=min(1.0,2*tail/(2**n)) if n else None)
