#!/usr/bin/env python3
"""M5OS の「起動」を n 回くり返し、成功・失敗・起動にかかった時間・失敗の種類を表にする（2026-12-19）。

目的: 起動の安定（ELF の読み込み・Net のその場起動・Wi-Fi）を、1 回の目視でなく回数で測る。実機の試験で使う（AGENTS.md 2 章の決まりを守る: 口は by-id・予告・fuser が空）。

1 回の手順:
  1. 口を開く（開く前と、詰まったときは、読むだけのリセット esptool read_flash 0x8000 を挟む。AGENTS.md 2 章 5）
  2. `launch <id> [flash|sd|net]` を送る
  3. 返事（--ready）が出るまで待つ。--ready-cmd があれば 3 秒ごとに送り直す（tools/seq.py の until: 方式。起動の時間の揺れを吸収する）
  4. --hold 秒そのまま待つ（アプリが動き続けるか。落ちれば reset の記録が出る）
  5. OS の一覧へ戻す（--back "t back" など。無ければリセット）。`ver` が答えたら次へ

使い方:
  python3 tools/launchloop.py --port /dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_<MAC>-if00 \\
      --app chaoshead --where net --n 20 --ready "T HEAD OK" --ready-cmd "t ui" --hold 10 --back "t back"

  --where   flash | sd | net（省くと `launch <id>` だけ＝SD にあれば SD）。net は目録をその場で取って置き場に書かずに起動（--net-opt でつないだまま/切る）
  --net-opt keep | cut   --where net のとき `launch <id> net keep|cut` を送る（省くと設定の既定）
  --ready   アプリが起動したと見なす返事（出力に含まれる文字列）。省くと、`[os] elf entry=` が出たら（OS が app_main を呼ぶ直前）
  --timeout 返事を待つ最長の秒（既定 60）。超えたら失敗（種類 timeout）
  --back    アプリから OS の一覧へ戻す命令（例 "t back"）。省く・戻れなければリセット（読むだけの esptool）
  --no-reset  esptool のリセットを使わない（口が詰まったとき以外）

失敗の種類: timeout（返事なし）・launch_err（launch が ERR）・run_err（OS が起動できなかった）・net_*（Wi-Fi・取得・sha256）・crash（Backtrace・Guru・panic のリセット）・no_ver（戻れない）
実機では、この道具を走らせる人（司令塔）だけが動かす。
"""
import argparse
import os, shutil
import re
import statistics
import subprocess
import sys
import tempfile
import time

try:
    import serial
except ImportError:  # --help だけは通す
    serial = None

ESPTOOL = os.environ.get("ESPTOOL") or shutil.which("esptool") or os.path.expanduser("~/.platformio/penv/bin/esptool")   # PATH に無いとき（Claude の環境）は PlatformIO の物


def reset_device(port, wait_open=True):
    """読むだけの操作でリセットする（AGENTS.md 2 章 5）。by-id の口は十数秒消えるので、出るまで待って、出てから 15 秒置く"""
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "x.bin")
        # watchdog のリセットは USB ごと戻す。RTS（hard_reset）では、起動の途中に書いて止まった入力が CoreS3 で解けない（AGENTS.md 2 章 5）
        subprocess.run([ESPTOOL, "--port", port, "--after", "watchdog_reset", "read_flash", "0x8000", "0x20", out],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    if wait_open:
        time.sleep(1)
        end = time.time() + 40
        while not os.path.exists(port) and time.time() < end:
            time.sleep(0.2)


class Port:
    """DTR/RTS を動かさずに開く。口が切れたら（deep sleep の再起動・アプリの起動）開き直して読み続ける"""

    def __init__(self, path):
        self.path = path
        self.s = None
        self.out = ""
        self.open()

    def open(self, timeout=60):
        end = time.time() + timeout
        while time.time() < end:
            try:
                # tools/seq.py と同じ開き方（DTR・RTS を既定のまま）。False にして開き直すと、USB-JTAG の口では
                # 再起動の途中の機器をもう一度リセットすることがあり、起動の要求（osreq）を取った直後に止まった（2026-12-19 StopWatch）
                s = serial.Serial(self.path, 115200, timeout=0.05, write_timeout=3)
                self.s = s
                return True
            except Exception:
                time.sleep(0.2)
        return False

    def pump(self, sec):
        end = time.time() + sec
        while time.time() < end:
            try:
                d = self.s.read(4096)
                if d:
                    self.out += d.decode("utf-8", "replace")
            except Exception:
                try:
                    self.s.close()
                except Exception:
                    pass
                if not self.open(20):
                    return

    def send(self, line):
        for _ in range(2):
            try:
                self.s.write((line + "\n").encode())
                return True
            except Exception:
                if not self.open(20):
                    return False
        return False

    def quiet(self, maxsec=8, gap=1.2):
        """起動の出力が静まるまで書かずに読み流す（起動の途中に書くと口が詰まる。AGENTS.md 2 章 5）"""
        end = time.time() + maxsec
        last = time.time()
        n = len(self.out)
        while time.time() < end:
            self.pump(0.2)
            if len(self.out) != n:
                n = len(self.out)
                last = time.time()
            elif time.time() - last > gap:
                return

    def first_line(self, sec=20):
        """書かずに読み、機器が最初の行を出すまで待つ（それより前に書くと入力が止まる。AGENTS.md 2 章 5）"""
        end = time.time() + sec
        n = len(self.out)
        while time.time() < end:
            self.pump(0.1)
            if "\n" in self.out[n:]:
                return True
        return False

    def wait_for(self, pats, sec, resend=None, every=3.0):
        """pats のどれかが新しい出力に出るまで待つ。resend があれば every 秒ごとに送る。出た位置の文字列（出なければ None）"""
        mark = len(self.out)
        end = time.time() + sec
        nxt = time.time() + every
        while time.time() < end:
            self.pump(0.2)
            seg = self.out[mark:]
            for p in pats:
                if p in seg:
                    return p
            if resend and time.time() >= nxt:
                self.send(resend)
                nxt = time.time() + every
        return None

    def close(self):
        try:
            self.s.close()
        except Exception:
            pass


CRASH = re.compile(r"Backtrace:|Guru Meditation|abort\(\)|rst:0x(c|f|b|7|8|9|10)\b|Stack canary|assert failed|panic'ed", re.I)


def classify(seg, launch_err_line):
    """出力の断片から失敗の種類を決める。成功は None"""
    if launch_err_line:
        return "launch_err"
    m = re.search(r"\[os\] net wifi=\d+ms get=\d+ms bytes=\d+ sha=\w+ cache=err:([^\r\n]*)", seg)
    if m:
        e = m.group(1)
        if "Wi-Fi" in e:
            return "net_wifi"
        if "sha256" in e:
            return "net_sha"
        return "net_get"
    if CRASH.search(seg):
        return "crash"
    return None


def one_round(p, a, i):
    """1 回分。戻り値: (成功か, 起動 ms, 失敗の種類, net の wifi・get ms)"""
    where = ""
    if a.where == "net":
        where = " net" + (" " + a.net_opt if a.net_opt else "")
    elif a.where:
        where = " " + a.where
    p.quiet()
    mark = len(p.out)
    t0 = time.time()
    if not p.send("launch %s%s" % (a.app, where)):
        return False, 0, "no_port", None
    pats = [a.ready] if a.ready else ["[os] elf entry="]
    # launch 自体は 1 回だけ送る（再起動するので）。返事の側へ ready-cmd を送り直す。ERR / run_err / net の失敗は早く見つけて打ち切る
    fail_pats = ["ERR ", "run_err=", "cache=err:"]
    got = None
    end = time.time() + a.timeout
    nxt = time.time() + 3
    while time.time() < end:
        p.pump(0.2)
        seg = p.out[mark:]
        if any(x in seg for x in pats):
            got = True
            break
        if "cache=err:" in seg:
            break
        if time.time() < t0 + 3 and re.search(r"^ERR ", seg, re.M):   # launch の直後の ERR だけ（ready-cmd の ERR は数えない）
            break
        if a.ready_cmd and time.time() >= nxt:
            p.send(a.ready_cmd)
            nxt = time.time() + 3
    ms = int((time.time() - t0) * 1000)
    seg = p.out[mark:]
    net = None
    m = re.search(r"\[os\] net wifi=(\d+)ms get=(\d+)ms", seg)
    if m:
        net = (int(m.group(1)), int(m.group(2)))
    err_line = re.search(r"^ERR .*$", seg, re.M)
    kind = classify(seg, err_line.group(0) if err_line else "")
    if got and not kind:
        # hold: アプリが動き続けるか（落ちれば reset の記録が出る）
        hold_mark = len(p.out)
        p.pump(a.hold)
        hseg = p.out[hold_mark:]
        if CRASH.search(hseg):
            kind = "crash"
    elif not got and not kind:
        kind = "timeout"
        # 返事が無いとき、OS が起動できなかっただけかもしれない（置き場に無い・sha256 不一致など）: ver の run_err を読む
        m2 = None
        for _ in range(2):
            vm = len(p.out)
            p.send("ver")
            p.pump(2.5)
            m2 = re.search(r"run_err=(.*?) req_seen=", p.out[vm:])
            if m2:
                break
        if m2 and m2.group(1).strip():
            kind = "run_err"
            print("[launchloop]   run_err=" + m2.group(1).strip(), flush=True)
    return (kind is None), ms, kind, net


def back_to_os(p, a):
    """OS の一覧へ戻す。ver が答えれば True。戻れなければリセット（--no-reset でなければ）して True/False"""
    if a.back:
        p.send(a.back)
        p.pump(1.0)
    r = p.wait_for(["launcher "], 25, resend="ver", every=3)
    if r:
        # 失敗の原因の記録（run_err）を残す
        return True
    return False


def summarize(rows, nets, a):
    ok = [r for r in rows if r[0]]
    ms = [r[1] for r in ok]
    kinds = {}
    for r in rows:
        if not r[0]:
            kinds[r[2]] = kinds.get(r[2], 0) + 1
    print()
    print("| 項目 | 値 |")
    print("|---|---|")
    print("| アプリ・置き場 | %s・%s%s |" % (a.app, a.where or "(既定)", (" " + a.net_opt) if a.net_opt else ""))
    print("| 回数 | %d |" % len(rows))
    print("| 成功 | %d |" % len(ok))
    print("| 失敗 | %d |" % (len(rows) - len(ok)))
    if ms:
        print("| 起動時間 中央値 | %d ms |" % statistics.median(ms))
        print("| 起動時間 最大 | %d ms |" % max(ms))
        print("| 起動時間 最小 | %d ms |" % min(ms))
    if nets:
        print("| net の wifi 中央値 / 最大 | %d / %d ms |" % (statistics.median([n[0] for n in nets]), max(n[0] for n in nets)))
        print("| net の get 中央値 / 最大 | %d / %d ms |" % (statistics.median([n[1] for n in nets]), max(n[1] for n in nets)))
    if kinds:
        print("| 失敗の種類 | %s |" % "、".join("%s=%d" % kv for kv in sorted(kinds.items())))
    print()
    print("| 回 | 結果 | 起動 ms | 失敗の種類 |")
    print("|---|---|---|---|")
    for i, r in enumerate(rows, 1):
        print("| %d | %s | %d | %s |" % (i, "成功" if r[0] else "失敗", r[1], r[2] or "-"))


def main():
    ap = argparse.ArgumentParser(description="M5OS の起動をくり返して成功率と時間を表にする", formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("--port", required=True, help="/dev/serial/by-id/… の口（ttyACM の番号は変わるので使わない）")
    ap.add_argument("--app", required=True, help="アプリの id")
    ap.add_argument("--where", choices=["flash", "sd", "net"], default="", help="置き場。省くと launch <id> だけ")
    ap.add_argument("--net-opt", choices=["keep", "cut"], default="", help="--where net のとき Wi-Fi をつないだまま渡すか切るか（省くと設定の既定）")
    ap.add_argument("--n", type=int, default=20, help="くり返す回数")
    ap.add_argument("--ready", default="", help="アプリの起動の返事（出力に含まれる文字列）。省くと `[os] elf entry=`")
    ap.add_argument("--ready-cmd", default="", help="返事が出るまで 3 秒ごとに送る命令（例 \"t ui\"）")
    ap.add_argument("--hold", type=float, default=10, help="返事の後、そのまま待つ秒（落ちないかを見る）")
    ap.add_argument("--back", default="", help="アプリから OS へ戻す命令（例 \"t back\"）。省くとリセット")
    ap.add_argument("--timeout", type=float, default=60, help="返事を待つ最長の秒")
    ap.add_argument("--no-reset", action="store_true", help="esptool のリセットを使わない")
    ap.add_argument("--log", default="", help="読んだ出力を全部このファイルへ書く（失敗の調べ）")
    a = ap.parse_args()
    if serial is None:
        sys.exit("pyserial が要ります（pip は使わず、既存の環境の pyserial を使う）")
    if a.n < 1:
        sys.exit("--n は 1 以上")

    if not a.no_reset:
        print("[launchloop] 最初のリセット", flush=True)
        reset_device(a.port)
    p = Port(a.port)
    if not p.s:
        sys.exit("口を開けません: " + a.port)
    # リセットの後は、前回のアプリの自動起動（USB リセットのときは 10 秒の待ち）が始まる前に入力して OS の一覧に留める（2026-12-19。3 秒ごとでは間に合わず、自動起動したアプリに launch が届いた）
    p.first_line()
    if not p.wait_for(["launcher "], 30, resend="ver", every=0.5):
        sys.exit("リセットの後に ver が答えません（自動起動に入ったかもしれません）")
    rows, nets = [], []
    for i in range(1, a.n + 1):
        ok, ms, kind, net = one_round(p, a, i)
        rows.append((ok, ms, kind, net))
        if net:
            nets.append(net)
        print("[launchloop] %d/%d %s %dms %s" % (i, a.n, "成功" if ok else "失敗", ms, kind or ""), flush=True)
        if i == a.n:
            break
        if not back_to_os(p, a):
            # 戻れない（詰まった）: 読むだけのリセット → 開き直す
            if a.no_reset:
                rows.append((False, 0, "no_ver", None))
                print("[launchloop] OS へ戻れません（--no-reset のため打ち切り）")
                break
            p.close()
            print("[launchloop] OS へ戻れない: リセットして続ける", flush=True)
            reset_device(a.port)
            p = Port(a.port)
            if not p.s:
                break
            p.first_line()
            if not p.wait_for(["launcher "], 30, resend="ver", every=0.5):
                rows.append((False, 0, "no_ver", None))   # 前の回の成功は消さない
                print("[launchloop] リセットしても ver が答えません。打ち切り")
                break
    p.close()
    if a.log:
        with open(a.log, "w") as f:
            f.write(p.out)
    summarize(rows, nets, a)
    return 0 if all(r[0] for r in rows) else 1


if __name__ == "__main__":
    sys.exit(main())
