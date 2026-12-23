# keytimer.py - W17 run 1 helper: a keyboard stopwatch on the laptop as the second method.
# One hand presses the board's BOOT key (GPIO 0), the other hand presses SPACE at the same
# moment; SPACE start/stop is timed with time.perf_counter() on the PC, independently of the
# board, and the reading (ms) is sent to the board exactly as if it had been typed.
#
# usage: python keytimer.py PORT OUTDIR
#   OUTDIR/run1.log             raw serial output of the board, byte for byte, from its reset
#   OUTDIR/run1_prediction.txt  the prediction, written before the first press
#   OUTDIR/run1_stopwatch.csv   every keyboard-stopwatch reading and what became of it
#   OUTDIR/run1_excluded.txt    board pair numbers that must be excluded, and why
import os, sys, time, threading, re, msvcrt
import serial

PORT, OUT = sys.argv[1], sys.argv[2]
MIN_VALID, MAX_VALID = 10, 15
TARGETS = [2, 4, 1, 3, 5, 2, 4, 1, 3, 5, 2, 4, 1, 3, 5]   # suggested seconds per pair, for range

lock = threading.Condition()
state = {"presses_open": 0, "awaiting": None, "pairs": {}, "booted": False, "stop": False}


def say(s=""):
    print(s, flush=True)


def flush_keys():
    while msvcrt.kbhit():
        msvcrt.getch()


def wait_release():
    while True:
        time.sleep(0.15)
        if not msvcrt.kbhit():
            return
        flush_keys()


def getkey(allowed):
    while True:
        c = msvcrt.getch()
        if c in (b"\x00", b"\xe0"):
            msvcrt.getch(); continue
        ch = c.decode("ascii", "ignore").lower()
        if ch in allowed:
            return ch


def reader(ser, log):
    buf = b""
    while not state["stop"]:
        d = ser.read(256)
        if not d:
            continue
        log.write(d); log.flush()
        buf += d
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            s = line.decode("ascii", "replace").strip()
            with lock:
                if s.startswith("# seq,ms"):
                    state["booted"] = True
                m = re.match(r"press,(\d+),(\d+)$", s)
                if m:
                    state["presses_open"] = 1 if state["presses_open"] == 0 and state["awaiting"] is None else state["presses_open"]
                m = re.match(r"interval,(\d+),(\d+)$", s)
                if m:
                    state["presses_open"] = 0
                    state["awaiting"] = (int(m.group(1)), int(m.group(2)))
                m = re.match(r"pair,(\d+),(\d+),(\d+)$", s)
                if m:
                    state["pairs"][int(m.group(1))] = (int(m.group(2)), int(m.group(3)))
                    state["awaiting"] = None
                if s.startswith("# a pair is open"):
                    state["extra_press"] = True
                lock.notify_all()
            if s.startswith(("press,", "interval,", "pair,", "#")):
                say("        board> " + s)


def wait_for(pred, sec):
    end = time.time() + sec
    with lock:
        while not pred():
            left = end - time.time()
            if left <= 0:
                return False
            lock.wait(left)
    return True


def send_ref(ser, ref):
    ser.write(("%d\n" % ref).encode()); ser.flush()


def close_stray(ser, excluded):
    with lock:
        open_ = state["presses_open"]
    if not open_:
        return
    say("   板子還留著一次多出來的按壓。請『只按 BOOT 一次』(不要按空白鍵)把它關掉 ...")
    if wait_for(lambda: state["awaiting"] is not None, 60):
        seq, dev = state["awaiting"]
        send_ref(ser, 1)
        wait_for(lambda: seq in state["pairs"], 2)
        excluded.append((seq, "closing a stray single press; reference sent as placeholder 1 ms"))
        say("   已關掉(第 %d 對作廢)。" % seq)
    state.pop("extra_press", None)


def main():
    os.makedirs(OUT, exist_ok=True)
    os.system("")
    say("=" * 78)
    say(" W17 run 1  -  板子 BOOT 鍵  vs  電腦鍵盤碼表(空白鍵)")
    say("=" * 78)
    say()
    pred = os.path.join(OUT, "run1_prediction.txt")
    if os.path.exists(pred):
        say(" 預測已在之前存檔(不再重問,以免變成事後預測):")
        say("   " + open(pred, encoding="utf-8").read().replace("\n", "\n   "))
    else:
        ask_prediction(pred)
    connect_and_run()


def ask_prediction(pred):
    say(" 第一步:預測(記錄表規定要在第一次按之前寫)")
    say()
    say("   1) 板子量到的時間,會比鍵盤碼表 長(L) 還是 短(S)?  請按 L 或 S")
    p1 = getkey("ls")
    say("      -> " + ("longer(板子比較長)" if p1 == "l" else "shorter(板子比較短)"))
    say("   2) 兩者差距的範圍(limits of agreement)是 幾十 ms(T) 還是 幾百 ms(H)?  請按 T 或 H")
    p2 = getkey("th")
    say("      -> " + ("tens of ms(幾十 ms)" if p2 == "t" else "hundreds of ms(幾百 ms)"))
    with open(pred, "w", encoding="utf-8") as f:
        f.write("written_at: %s (before the board was reset and before the first press)\n" % time.strftime("%Y-%m-%d %H:%M:%S"))
        f.write("direction: %s\n" % ("board reads LONGER than the stopwatch" if p1 == "l" else "board reads SHORTER than the stopwatch"))
        f.write("width: %s\n" % ("tens of ms" if p2 == "t" else "hundreds of ms"))
    say("   預測已存檔。")
    say()



def connect_and_run():
    say(" 手先不要碰 BOOT 鍵,等板子開機 ...")
    tries = 0
    while True:
        tries += 1
        ser = None
        try:
            ser = serial.Serial()
            ser.port, ser.baudrate, ser.timeout = PORT, 115200, 0.05
            ser.dtr = False; ser.rts = False
            ser.open()
            log = open(os.path.join(OUT, "run1.log"), "wb")
            state.update({"stop": False, "booted": False})
            th = threading.Thread(target=reader, args=(ser, log), daemon=True); th.start()
            ser.rts = True; time.sleep(0.12); ser.rts = False
            if wait_for(lambda: state["booted"], 6):
                break
            state["stop"] = True; th.join(1); log.close(); ser.close()
        except Exception as e:
            try:
                state["stop"] = True
                if ser: ser.close()
            except Exception:
                pass
        if tries == 1 or tries % 5 == 0:
            say(" !! 板子沒有回應。請把 USB 線拔掉,等 3 秒,再插回標示 COM 的孔。程式會自己等(第 %d 次嘗試)" % tries)
        time.sleep(3)
    say(" 板子開機了。")
    time.sleep(0.3)
    run_pairs(ser, log, th)


def run_pairs(ser, log, th):

    rows, excluded = [], []
    valid, k = 0, 0
    say()
    say(" 操作方式:左手拇指放在板子 BOOT 鍵,右手放在空白鍵。")
    say("          兩個『同時』按下 = 開始;數到建議的秒數,兩個『同時』再按一下 = 停止。")
    say("          不要按住 BOOT 的同時插拔 USB 或按 RST。")
    while valid < MAX_VALID:
        close_stray(ser, excluded)
        k += 1
        tgt = TARGETS[(k - 1) % len(TARGETS)]
        say()
        say("-" * 78)
        if valid >= MIN_VALID:
            say(" 已有 %d 筆有效資料(夠了)。再量一筆按空白鍵,結束按 Q。" % valid)
        else:
            say(" 第 %d 筆(有效 %d / 至少 %d)  建議這一筆約 %d 秒" % (k, valid, MIN_VALID, tgt))
        say(" 準備好後:BOOT + 空白鍵 同時按 -> 開始   (任何時候按 Q 結束並存檔)")
        flush_keys()
        c = getkey(" q")
        if c == "q":
            break
        t0 = time.perf_counter()
        start_wall = time.strftime("%H:%M:%S")
        say("   計時中 ...  數到約 %d 秒,BOOT + 空白鍵 同時再按一次 -> 停止" % tgt)
        wait_release()
        c2 = getkey(" q")
        if c2 == "q":
            break
        t1 = time.perf_counter()
        ref = int(round((t1 - t0) * 1000))
        say("   鍵盤碼表 = %d ms" % ref)
        wait_release()
        ok = wait_for(lambda: state["awaiting"] is not None, 3.0)
        time.sleep(0.15)
        with lock:
            aw, open_ = state["awaiting"], state["presses_open"]
        if ok and aw and not open_ and not state.pop("extra_press", False):
            seq, dev = aw
            send_ref(ser, ref)
            wait_for(lambda: seq in state["pairs"], 2)
            valid += 1
            say("   OK  第 %d 對:板子 %d ms,鍵盤 %d ms,差 = %+d ms" % (seq, dev, ref, dev - ref))
            rows.append((k, start_wall, ref, seq, dev, "valid"))
            continue
        # something did not line up: the board saw too few or too many presses
        say("   !! 板子和鍵盤沒有對上(BOOT 可能沒按到,或多按了一下)。這一筆作廢。")
        if aw:
            seq, dev = aw
            send_ref(ser, 1)
            wait_for(lambda: seq in state["pairs"], 2)
            excluded.append((seq, "board/keyboard presses out of step; reference sent as placeholder 1 ms"))
            rows.append((k, start_wall, ref, seq, dev, "EXCLUDED"))
        else:
            rows.append((k, start_wall, ref, "", "", "board saw <2 presses; nothing recorded"))
            with lock:
                seen = state["presses_open"]
            if not seen:
                say("   !! 這一筆板子『一次按壓都沒收到』。如果連續兩次這樣,板子可能當機了:")
                say("      按 Q 結束(已量到的資料會保存),拔插 USB 後告訴 Claude。")
        say("   重新來一次。")

    time.sleep(0.5)
    state["stop"] = True
    th.join(1)
    ser.close(); log.close()
    with open(os.path.join(OUT, "run1_stopwatch.csv"), "w", encoding="utf-8") as f:
        f.write("# keyboard stopwatch: Python time.perf_counter() on the laptop, SPACE pressed by the other hand\n")
        f.write("attempt,start_clock,keyboard_ms,board_seq,board_ms,status\n")
        for r in rows:
            f.write(",".join(str(x) for x in r) + "\n")
    with open(os.path.join(OUT, "run1_excluded.txt"), "w", encoding="utf-8") as f:
        if not excluded:
            f.write("none\n")
        for seq, why in excluded:
            f.write("pair %d: %s\n" % (seq, why))
    say()
    say("=" * 78)
    say(" 完成:有效 %d 筆,作廢 %d 筆。檔案已存好,這個視窗可以關掉了(按任意鍵)。" % (valid, len(excluded)))
    say("=" * 78)
    msvcrt.getch()


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print("ERROR:", e)
        msvcrt.getch()
