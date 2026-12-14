#!/usr/bin/env python3
"""M5BootLoader（CoreS3）の SD カードを PC から USB シリアルで操作する道具。
設計: docs/design.md 15 章。機器側の命令は src/sdremote.h。
（Wi-Fi 転送の経路は 2026-12-06 に廃止: 機器の Wi-Fi 転送・USB ストレージ・設定ページを消し、設定は ControlDeck の USB 登録に置き換えた）

接続:
  --port /dev/ttyACM0       （省略時、Espressif の USB が 1 つだけ見つかればそれ。中継の socket://… も可）

命令:
  ls [-r] <dir>                          SD の一覧
  put <local> <sd_path>                  1 つのファイルを送る（.tmp に書いて CRC で照合してから置き換え）
  get <sd_path> <local>
  sha <sd_path>
  rm <sd_path>   mkdir <sd_dir>
  push-elf … [--save-sync] [--save-exclude k1,k2] [--no-save-sync]   セーブの同期（無指定なら機器の上の今の save を引き継ぐ）
  push-app <id> <firmware.bin> --name N --version V [--description D] [--icon icon.png] [--color #RRGGBB] [--install]
                                         /apps/<id>/app.bin と app.json（sha256 入り）を置く。--install は USB で「SD から面へ入れる」まで行う
  install <id> / boot <id>               機器に SD から面へ入れさせる・起動させる（USB のみ）
  apps                                   SD のアプリの一覧
  sync <手元のフォルダ> <SD のフォルダ> [--delete-extra] [--verify] [--dry-run]
                                         sha256 の台帳（<SD のフォルダ>/.sha256sum）で差分だけ送る
  bench [--size N]                       送る・受け取るの実測（MB/s）。/.bench/ に一時のファイルを置いて消す

USB を開くとき DTR/RTS を動かさない（USB-Serial-JTAG はこれでリセットされることがある）。
"""
import re
import argparse, base64, hashlib, json, os, struct, sys, threading, time, zlib

BLOCK_DEFAULT, WINDOW_DEFAULT = 16384, 2
LEDGER = ".sha256sum"


def crc32(b, c=0):
    return zlib.crc32(b, c) & 0xFFFFFFFF


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def file_crc(p):
    c = 0
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            c = crc32(b, c)
    return c


class DevError(Exception):
    pass


# ---------------------------------------------------------------- USB シリアル
class Usb:
    name = "usb"

    def __init__(self, port):
        import serial
        if "://" in port:
            # 中継（例: socket://127.0.0.1:7781）。口を開いたままの中継を使えば、開くたびの再起動が起きない。
            self.ser = serial.serial_for_url(port, timeout=0.2, write_timeout=3)
        else:
            # リセットの直後は by-id の口が数秒〜十数秒消える（2026-12-14: 12 秒で戻らず push-elf が失敗した・#25）。出るまで最長 30 秒待つ
            end = time.time() + 30
            while not os.path.exists(port) and time.time() < end:
                time.sleep(0.5)
            self.ser = serial.Serial()
            self.ser.port = port
            self.ser.baudrate = 115200
            self.ser.timeout = 0.2
            self.ser.dtr = False   # 開いてもリセットさせない
            self.ser.rts = False
            self.ser.write_timeout = 3   # 機器が受け取らない間（再起動中）に write が止まり続けないように
            self.ser.open()
        self.lock = threading.Lock()
        self.block, self.window = BLOCK_DEFAULT, WINDOW_DEFAULT
        # DTR/RTS を動かさなくても、CoreS3 は口を開くと再起動する（実機 2026-12-06: rst:0x15 USB_UART_CHIP_RESET）。
        # 再起動の間に書くと USB-Serial-JTAG の口が詰まり、その後の書き込みが全部止まる（実機で確認）。
        # そのため起動の出力が静まるまで（出力が 1.2 秒途切れるまで・最長 6 秒）何も書かずに読み流してから、caps をくり返す。
        # 再起動の記録（rst:）が見えたら、そこから 5 秒は書かない（起動の終わりまでに書くと詰まった。実測で 3.5 秒は不可・7 秒は可）。
        # 何も出ないとき（直前に別の道具がリセットした）も 5 秒待つ。一度詰まると機器のリセット（esptool の hard-reset）まで戻らない。
        quiet_end, last, seen, booted = time.time() + 9, time.time(), False, None
        while time.time() < quiet_end:
            data = self.ser.read(4096)
            if data:
                last, seen = time.time(), True
                if b"rst:" in data and booted is None:
                    booted = time.time()
            elif time.time() - last > (1.2 if seen else 5) and (booted is None or time.time() - booted > 5):
                break
        end = time.time() + 25   # 口が出てから応答までに 15〜20 秒かかることがある（2026-12-14 両機種・#25）
        while True:
            try:
                self.caps()
                break
            except Exception:
                if time.time() > end:
                    raise DevError("USB: ランチャーが応答しない（" + port + "）")
                time.sleep(0.5)

    def readline(self, timeout=5):
        end = time.time() + timeout
        buf = b""
        while time.time() < end:
            ch = self.ser.read(1)
            if not ch:
                continue
            if ch == b"\n":
                return buf.rstrip(b"\r").decode("utf-8", "replace")
            buf += ch
        raise DevError("timeout: " + buf.decode("utf-8", "replace"))

    def command(self, line, timeout=10, until=None):
        """1 行送って、OK/ERR/until の行まで読む。途中の行を並べて返す（最後の行は OK/ERR/until）"""
        self.ser.reset_input_buffer()
        self.ser.write((line + "\n").encode())
        out = []
        while True:
            ln = self.readline(timeout)
            out.append(ln)
            if ln.startswith("ERR"):
                raise DevError(line.split()[0] + ": " + ln)
            if (until is not None and ln == until) or (until is None and ln.startswith("OK")):
                return out

    def caps(self):
        with self.lock:
            r = self.command("caps", timeout=1.5)[-1]
        for kv in r.split()[3:]:
            k, _, v = kv.partition("=")
            if k == "block": self.block = int(v)
            if k == "window": self.window = int(v)

    def ls(self, d, recursive=True):
        with self.lock:
            lines = self.command(("ls -r " if recursive else "ls ") + d, timeout=60, until="END")
        out = {}
        for ln in lines[:-1]:
            if ln.startswith("F "):
                _, rest = ln.split(" ", 1)
                path, _, size = rest.rpartition(" ")
                out[path] = int(size)
        return out

    def sha(self, path):
        with self.lock:
            r = self.command("sha " + path, timeout=120)[-1].split()
        return r[2]

    def rm(self, path):
        with self.lock:
            self.command("rm " + path, timeout=60)

    def mkdir(self, path):
        with self.lock:
            self.command("mkdir " + path)

    def put_bytes(self, path, data, progress=None):
        size, crc = len(data), crc32(data)
        with self.lock:
            self.ser.reset_input_buffer()
            self.ser.write(("put %s %d %08x\n" % (path, size, crc)).encode())
            while True:
                ln = self.readline(10)
                if ln.startswith("READY"):
                    _, b, w = ln.split()
                    block, window = int(b), int(os.environ.get("SDCTL_WINDOW", w))   # SDCTL_WINDOW=1 は古い機器（受信の入れ物が足りない版）への逃げ道
                    break
                if ln.startswith("ERR"):
                    raise DevError("put: " + ln)
            self.ser.timeout = 10
            inflight = 0

            def ack():
                # 受け取りの印は "."。機器の裏の仕事（起動直後のセーブの同期の "wifi: …"・"[save] …" など）の記録の行が
                # 挟まることがあるので、ERR 以外の行は読み飛ばして印を待つ（2026-12-12: put が "wifi: primary" で止まった）
                end = time.time() + 10
                while time.time() < end:
                    a = self.ser.read(1)
                    if a == b".":
                        return
                    if not a:
                        continue
                    rest = (a + self.ser.readline()).decode("utf-8", "replace").strip()
                    if rest.startswith("ERR"):
                        raise DevError("put: " + rest)
                raise DevError("put: 受け取りの印が来ない")
            sent = 0
            for o in range(0, size, block):
                chunk = data[o:o + block]
                self.ser.write(chunk)
                inflight += 1
                sent += len(chunk)
                if inflight >= window:
                    ack(); inflight -= 1
                if progress: progress(len(chunk))
            while inflight:
                ack(); inflight -= 1
            self.ser.timeout = 0.2
            end = time.time() + 30
            while True:   # 記録の行を読み飛ばして OK / ERR を待つ
                r = self.readline(max(1, end - time.time()))
                if r.startswith("OK"):
                    break
                if r.startswith("ERR") or time.time() > end:
                    raise DevError("put: " + r)

    def put_file(self, path, local, progress=None):
        with open(local, "rb") as f:
            self.put_bytes(path, f.read(), progress)   # 1 ファイルずつ丸ごと読む（最大でも数 MB の素材・app.bin）

    def get_bytes(self, path):
        with self.lock:
            self.ser.reset_input_buffer()
            self.ser.write(("get %s\n" % path).encode())
            ln = self.readline(10)
            if ln.startswith("ERR"): raise DevError("get: " + ln)
            if not ln.startswith("DATA "): raise DevError("get: " + ln)
            n = int(ln.split()[1])
            # 全体の時間ではなく「途切れ」で打ち切る（USB シリアルは約 0.2MB/s で、2MB は 10 秒を超える。実機 2026-12-06）
            chunks, got, last = [], 0, time.time()
            while got < n and time.time() - last < 10:
                part = self.ser.read(min(65536, n - got))
                if part: chunks.append(part); got += len(part); last = time.time()
            data = b"".join(chunks)
            self.ser.timeout = 0.2
            if len(data) != n: raise DevError("get: short read")
            self.readline(5)                      # 空行（"\n" の後の改行）
            r = self.readline(5)
            if not r.startswith("OK") or int(r.split()[1], 16) != crc32(data):
                raise DevError("get: crc " + r)
        return data

    def install(self, id_):
        with self.lock:
            self.ser.reset_input_buffer()
            self.ser.write(("install %s\n" % id_).encode())
            while True:
                ln = self.readline(120)
                if ln.startswith("OK"): return ln
                if ln.startswith("ERR"): raise DevError(ln)

    def boot(self, id_):
        with self.lock:
            self.command("boot " + id_, timeout=5)


# ---------------------------------------------------------------- 接続
def find_port():
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    ps = [p.device for p in list_ports.comports() if p.vid == 0x303A]
    return ps[0] if len(ps) == 1 else None


def connect(a):
    port = a.port or find_port()
    if not port:
        raise SystemExit("USB の機器が見つかりません。--port を指定してください")
    try:
        return Usb(port)
    except DevError:
        raise
    except Exception as e:
        raise SystemExit("USB を開けません: %s" % e)


def put_speed(t, size, tag):
    """size バイトを送って MB/s を返す。/.bench/ に置いて消す"""
    data = os.urandom(size)
    s = time.time()
    p = "/.bench/%s.bin" % tag
    t.put_bytes(p, data)
    v = size / (time.time() - s) / 1e6
    try: t.rm(p)
    except DevError: pass
    return v


# ---------------------------------------------------------------- 同期
def local_tree(src):
    files = {}
    for root, _, names in os.walk(src):
        for n in names:
            p = os.path.join(root, n)
            files[os.path.relpath(p, src).replace(os.sep, "/")] = p
    return files


def read_ledger(t, sd_dir):
    try:
        txt = t.get_bytes(sd_dir + "/" + LEDGER).decode("utf-8")
    except DevError:
        return {}
    out = {}
    for ln in txt.splitlines():
        h, _, rel = ln.partition("  ")
        if len(h) == 64 and rel: out[rel] = h
    return out


def sync(a, t):
    src = a.args[0]
    sd = "/" + a.args[1].strip("/")
    if not os.path.isdir(src): raise SystemExit("手元のフォルダがありません: " + src)
    lt = local_tree(src)
    lead = t
    dev = {}
    try:
        dev = {k[len(sd) + 1:]: v for k, v in lead.ls(sd, True).items() if k.startswith(sd + "/")}
    except DevError:
        pass   # まだ無いフォルダ（初回）
    ledger = read_ledger(lead, sd)
    todo, same = [], 0
    for rel, p in sorted(lt.items()):
        size = os.path.getsize(p)
        if rel == LEDGER: continue
        if rel in dev and dev[rel] == size:
            h = ledger.get(rel)
            if h is None and a.verify:
                h = lead.sha(sd + "/" + rel)
            if h is not None:
                if h == sha256_file(p):
                    same += 1
                    continue
            elif not a.verify:
                same += 1   # 台帳に無いがサイズが同じ: 同じとみなす（--verify で照合）
                continue
        todo.append((rel, p, size))
    extra = [r for r in dev if r not in lt and r != LEDGER]
    total = sum(s for _, _, s in todo)
    print("手元 %d 件 / 同じ %d / 送る %d（%.1f MB）/ 機器にだけある %d" % (len(lt), same, len(todo), total / 1e6, len(extra)), file=sys.stderr)
    if a.dry_run:
        for rel, _, s in todo: print("送る", rel, s)
        for r in extra: print("消す" if a.delete_extra else "余り", r)
        return
    # 大きいファイルから。manifest 的な物は最後（--last）
    last = set(a.last or [])
    order = sorted([x for x in todo if x[0] not in last], key=lambda x: -x[2]) + [x for x in todo if x[0] in last]
    done_bytes, done_files, errors = 0, 0, []
    t0 = time.time()
    newled = dict(ledger)
    for rel, p, size in order:
        ok = False
        for attempt in (1, 2, 3):
            try:
                t.put_file(sd + "/" + rel, p)
                ok = True
                break
            except Exception as e:
                if attempt == 3: errors.append("%s: %s" % (rel, e))
                else: time.sleep(0.5)
        if not ok: continue
        done_bytes += size; done_files += 1
        newled[rel] = sha256_file(p)
        el = time.time() - t0
        print("\r%d/%d 件  %.1f/%.1f MB  %.2f MB/s   " % (done_files, len(todo), done_bytes / 1e6, total / 1e6, done_bytes / 1e6 / max(el, .1)), end="", file=sys.stderr)
    print(file=sys.stderr)
    if a.delete_extra:
        for r in extra:
            try: lead.rm(sd + "/" + r); newled.pop(r, None)
            except DevError as e: errors.append("rm %s: %s" % (r, e))
    body = "".join("%s  %s\n" % (h, r) for r, h in sorted(newled.items()) if r in lt).encode()
    lead.put_bytes(sd + "/" + LEDGER, body)
    el = time.time() - t0
    print("送りました %d 件 %.1f MB を %.1f 秒（%.2f MB/s）。失敗 %d" % (done_files, done_bytes / 1e6, el, done_bytes / 1e6 / max(el, .1), len(errors)), file=sys.stderr)
    for e in errors: print("失敗:", e, file=sys.stderr)
    if errors: sys.exit(1)


# ---------------------------------------------------------------- アプリ
def icon_b64(path):
    from PIL import Image   # 任意（--icon を使うときだけ）
    im = Image.open(path).convert("RGB").resize((32, 32))
    raw = bytearray()
    for r, g, b in im.getdata():
        raw += struct.pack("<H", ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))
    return base64.b64encode(bytes(raw)).decode()


def push_app(a, t):
    id_, binp = a.args[0], a.args[1]
    size = os.path.getsize(binp)
    if size < 65536: raise SystemExit("app.bin が小さすぎます（64KB 未満）")
    meta = {"name": a.name or id_, "version": a.version or "1", "sha256": sha256_file(binp)}
    if a.description: meta["description"] = a.description
    if a.icon: meta["icon"] = icon_b64(a.icon)
    if a.color:
        if not re.fullmatch(r"#?[0-9a-fA-F]{6}", a.color): raise SystemExit("--color は #RRGGBB の形で")
        meta["color"] = a.color if a.color.startswith("#") else "#" + a.color
    t.put_file("/apps/%s/app.bin" % id_, binp)
    t.put_bytes("/apps/%s/app.json" % id_, json.dumps(meta, ensure_ascii=False).encode())
    print("登録しました /apps/%s（%d バイト sha256 %s…）" % (id_, size, meta["sha256"][:12]))
    if a.install:
        print(t.install(id_))


def push_elf(a, t):
    """M5OS: ELF アプリを置く（/apps/<id>/app.elf と app.json）。--flash は CoreS3 の本体の FAT（/ffat/apps）。StopWatch は常に本体"""
    id_, elfp = a.args[0], a.args[1]
    with open(elfp, "rb") as f:
        head = f.read(4)
    if head != b"\x7fELF": raise SystemExit("ELF ではありません")
    size = os.path.getsize(elfp)
    meta = {"name": a.name or id_, "version": a.version or "1", "sha256": sha256_file(elfp)}
    if a.description: meta["description"] = a.description
    if a.icon: meta["icon"] = icon_b64(a.icon)
    if a.color: meta["color"] = a.color if a.color.startswith("#") else "#" + a.color
    if a.stack: meta["stack"] = a.stack
    base = ("/ffat" if a.flash else "") + "/apps/%s/" % id_
    # セーブの同期（docs/savesync.md）。--save-sync / --save-exclude で指定。--no-save-sync で外す。
    # どれも無ければ、機器の上の今の app.json の "save" を引き継ぐ（置き直しで同期の設定が消えないように）
    if a.save_sync or a.save_exclude:
        meta["save"] = {"sync": True}
        if a.save_exclude: meta["save"]["exclude"] = [k for k in a.save_exclude.split(",") if k]
    elif not a.no_save_sync:
        try:
            old = json.loads(t.get_bytes(base + "app.json"))
            if isinstance(old.get("save"), dict): meta["save"] = old["save"]
        except Exception:
            pass
    t.put_file(base + "app.elf", elfp)
    t.put_bytes(base + "app.json", json.dumps(meta, ensure_ascii=False).encode())
    print("置きました %s（%d バイト sha256 %s…）%s" % (base, size, meta["sha256"][:12], " save=" + json.dumps(meta["save"], ensure_ascii=False) if "save" in meta else ""))
    if a.launch:
        with t.lock:
            t.command(("launch %s %s" % (id_, "flash" if a.flash else "")).strip(), timeout=10)
        print("起動を頼みました")


def bench(a, t):
    size = a.size
    rows = [("put", put_speed(t, size, "b1"))]
    data = os.urandom(size)
    t.put_bytes("/.bench/g.bin", data)
    s = time.time(); t.get_bytes("/.bench/g.bin"); rows.append(("get", size / (time.time() - s) / 1e6))
    t.rm("/.bench/g.bin")
    for k, v in rows: print("usb %-4s %6.2f MB/s" % (k, v))
    try: t.rm("/.bench")
    except DevError: pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd")
    ap.add_argument("args", nargs="*")
    ap.add_argument("--port")
    ap.add_argument("--name"); ap.add_argument("--version"); ap.add_argument("--description"); ap.add_argument("--icon"); ap.add_argument("--color", help="アイコンの色 #RRGGBB（絵が無いとき）")
    ap.add_argument("--install", action="store_true")
    ap.add_argument("--flash", action="store_true", help="push-elf: CoreS3 の本体の FAT へ置く（既定は SD。StopWatch は常に本体）")
    ap.add_argument("--save-sync", action="store_true", help="push-elf: app.json に save.sync を入れる（セーブを SD・ControlDeck・機器のあいだで同期。docs/savesync.md）")
    ap.add_argument("--save-exclude", help="push-elf: 同期しない NVS の鍵（カンマ区切り。例 sound,vol）。--save-sync を含む")
    ap.add_argument("--no-save-sync", action="store_true", help="push-elf: save を入れない（指定が無ければ機器の上の今の save を引き継ぐ）")
    ap.add_argument("--launch", action="store_true", help="push-elf: 置いたら起動する")
    ap.add_argument("--stack", type=int, default=0, help="push-elf: アプリのスタック（バイト）。16KB より大きいときだけ別のタスクで動かす")
    ap.add_argument("--delete-extra", action="store_true"); ap.add_argument("--verify", action="store_true"); ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--last", nargs="*", help="sync で最後に送るファイル（SD のフォルダからの相対）")
    ap.add_argument("--size", type=int, default=1 << 20)
    ap.add_argument("-r", action="store_true")
    a = ap.parse_intermixed_args()
    first = usb = connect(a)
    c = a.cmd
    if c == "ls":
        d = a.args[0] if a.args else "/"
        for k, v in sorted(first.ls(d, a.r).items()): print(v, k)
    elif c == "put":
        usb.put_file(a.args[1], a.args[0]); print("OK")
    elif c == "get":
        open(a.args[1], "wb").write(first.get_bytes(a.args[0])); print("OK")
    elif c == "sha": print(first.sha(a.args[0]))
    elif c == "rm": first.rm(a.args[0]); print("OK")
    elif c == "mkdir": first.mkdir(a.args[0]); print("OK")
    elif c == "push-app": push_app(a, usb)
    elif c == "push-elf": push_elf(a, usb)
    elif c == "install": print(usb.install(a.args[0]))
    elif c == "boot": usb.boot(a.args[0]); print("OK")
    elif c == "apps":
        for p, s in sorted(first.ls("/apps", True).items()):
            if p.endswith("/app.json"):
                j = json.loads(first.get_bytes(p)); print(p.split("/")[2], j.get("name"), "v" + str(j.get("version")), (j.get("sha256") or "")[:12])
    elif c == "sync": sync(a, usb)
    elif c == "bench": bench(a, usb)
    else: ap.error("知らない命令: " + c)


if __name__ == "__main__":
    try:
        main()
    except DevError as e:
        sys.exit("エラー: %s" % e)
