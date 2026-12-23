# W14 (Thu 17 Dec 2026) — Safe Updates and Honest Numbers

BME 3301 Embedded Systems, team 4. Deliverables of the three W14 labs. The individual record
sheet is submitted through the class Google Form and is not in this public repo.

| Part | Files | Result |
|---|---|---|
| A · Signed OTA | [ota/w15/](ota/w15/) `gate.log`, `ota.log`, `ota_update.log`, `ota_tamper.log` | gate ACCEPT / REFUSE; update app0 → app1; interrupted update stayed on app1; tampered update MISMATCH → refuse. `report.py`: all three single-block logs valid |
| B · Board vs stopwatch | [verify/w17/](verify/w17/) `run1.log`, `run1_pairs.csv`, `run1.svg` | n = 11, bias +88.45 ms (95 % CI −58.78 to +235.69), limits −341.09 to +518.00 ms, verdict NONE (no acceptable difference declared) |
| C · Intended use | [classification.txt](classification.txt), [challenge sheet photo](intended_use_challenge_team4.jpg), [typed copy](INTENDED_USE_CHALLENGE_team4.md), [DEVICE_STATEMENT.md](DEVICE_STATEMENT.md) | sentence written by team 4, read by team 6, rewritten |

## How run 1 differs from the lab guide

Run 1 was measured on 2026-12-23, 17:20–17:21, not in class.

- **Button:** no external button was available, so the board's own BOOT key (GPIO 0) was used.
  [verify/tools/interval_logger_boot_key.cpp](verify/tools/interval_logger_boot_key.cpp) is the
  pack's `interval_logger.cpp` with `BTN_PIN` changed from 4 to 0 and the banner text changed;
  nothing else.
- **Reference:** no stopwatch was available, so the reference was a keyboard stopwatch on the
  laptop, [verify/tools/keytimer.py](verify/tools/keytimer.py): it times two SPACE presses with
  `time.perf_counter()` and sends the reading to the board in place of typing it. One hand pressed
  BOOT, the other pressed SPACE at the same moments. Its own record is
  `verify/w17/run1_stopwatch.csv`; the prediction was saved at 17:09:18, before the first press,
  in `verify/w17/run1_prediction.txt`. No pair was excluded (`run1_excluded.txt`).

## Reproduce

From the course pack's `ota\` and `verify\` folders:

```
python scripts/report.py w15/gate.log
python scripts/report.py w15/ota_update.log
python scripts/report.py w15/ota_tamper.log
python scripts/bland_altman.py w17/run1_pairs.csv --max-dt 0 --svg w17/run1.svg
python scripts/bland_altman.py w17/run1_pairs.csv --max-dt 0 --demo-offset 500
```
