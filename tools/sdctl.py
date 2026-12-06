#!/usr/bin/env python3
"""M5BootLoader（CoreS3）の SD カードを PC から操作する道具。経路は USB シリアル（命令）と Wi-Fi（HTTP）の 2 つで、片方でも両方でも使える。
設計: docs/design.md 15 章。機器側の命令は src/sdremote.h、HTTP の API は src/sdweb.h。

接続:
  USB:   --port /dev/ttyACM0       （省略時、Espressif の USB が 1 つだけ見つかればそれ。--port none で使わない）
  Wi-Fi: --host 192.168.x.x --pin 123456   （機器のメニュー「Wi-Fi 転送」の画面に出る住所と暗証番号。環境変数 SDCTL_HOST / SDCTL_PIN でも可）
  --via usb|wifi|both|auto   転送路（既定 auto: 両方使えるなら最初に短い試し送りで速さを測り、速い方・併用の合計が速ければ併用）

命令:
  ls [-r] <dir>                          SD の一覧
  put <local> <sd_path>                  1 つのファイルを送る（.tmp に書いて CRC で照合してから置き換え）
  get <sd_path> <local>
  sha <sd_path>
  rm <sd_path>   mkdir <sd_dir>
  push-app <id> <firmware.bin> --name N --version V [--description D] [--icon icon.png] [--install]
                                         /apps/<id>/app.bin と app.json（sha256 入り）を置く。--install は USB で「SD から面へ入れる」まで行う
  install <id> / boot <id>               機器に SD から面へ入れさせる・起動させる（USB のみ）
  apps                                   SD のアプリの一覧（Wi-Fi か USB）
  sync <手元のフォルダ> <SD のフォルダ> [--delete-extra] [--verify] [--dry-run]
                                         sha256 の台帳（<SD のフォルダ>/.sha256sum）で差分だけ送る。両経路ならファイル単位で振り分けて並行に送る
  bench [--size N]                       経路ごと・併用の実測（MB/s）。/.bench/ に一時のファイルを置いて消す

USB を開くとき DTR/RTS を動かさない（USB-Serial-JTAG はこれでリセットされることがある）。
"""
import argparse, base64, glob, hashlib, http.client, json, os, queue, struct, sys, threading, time, urllib.parse, zlib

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
            # CoreS3 は口を開くと再起動することがあり、Wi-Fi 転送の画面が終わってしまうため、USB と Wi-Fi を併用するときはこちらを使う。
            self.ser = serial.serial_for_url(port, timeout=0.2, write_timeout=3)
        else:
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
        end = time.time() + 10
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
                a = self.ser.read(1)
                if a != b".":
                    rest = (a + self.ser.readline()).decode("utf-8", "replace")
                    raise DevError("put: " + rest.strip())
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
            r = self.readline(30)
            if not r.startswith("OK"):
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


# ---------------------------------------------------------------- Wi-Fi（HTTP）
class Wifi:
    name = "wifi"

    def __init__(self, host, pin, port=80):
        self.host, self.port, self.pin = host, port, pin
        self.req("GET", "/api/ping")   # つながるか

    def conn(self):
        return http.client.HTTPConnection(self.host, self.port, timeout=30)

    def req(self, method, path, body=None, headers=None, expect_json=True):
        h = {"X-PIN": self.pin}
        h.update(headers or {})
        c = self.conn()
        try:
            c.request(method, path, body=body, headers=h)
            r = c.getresponse()
            data = r.read()
        finally:
            c.close()
        if r.status >= 300:
            raise DevError("%s %s: %d %s" % (method, path, r.status, data.decode("utf-8", "replace")))
        return json.loads(data) if expect_json and data[:1] in (b"{", b"[") else data

    @staticmethod
    def enc(p):
        return urllib.parse.quote(p, safe="/")

    def ls(self, d, recursive=True):
        out = {}
        r = self.req("GET", "/api/ls?path=" + urllib.parse.quote(d, safe=""))
        for it in r["items"]:
            full = (d.rstrip("/") + "/" + it["n"])
            if it["d"]:
                if recursive: out.update(self.ls(full, True))
            else:
                out[full] = it["s"]
        return out

    def sha(self, path):
        return hashlib.sha256(self.get_bytes(path)).hexdigest()   # HTTP には sha の API が無いので取り寄せて計算する

    def rm(self, path):
        self.req("DELETE", "/api/sd" + self.enc(path))

    def mkdir(self, path):
        self.req("POST", "/api/mkdir?path=" + urllib.parse.quote(path, safe=""))

    def put_bytes(self, path, data, progress=None):
        c = self.conn()
        try:
            c.putrequest("PUT", "/api/sd" + self.enc(path))
            c.putheader("X-PIN", self.pin)
            c.putheader("X-CRC32", "%08x" % crc32(data))
            c.putheader("Content-Length", str(len(data)))
            c.endheaders()
            for o in range(0, len(data), 65536):
                c.send(data[o:o + 65536])
                if progress: progress(min(65536, len(data) - o))
            r = c.getresponse()
            body = r.read()
        finally:
            c.close()
        if r.status >= 300:
            raise DevError("put: %d %s" % (r.status, body.decode("utf-8", "replace")))

    def put_file(self, path, local, progress=None):
        with open(local, "rb") as f:
            self.put_bytes(path, f.read(), progress)

    def get_bytes(self, path):
        return self.req("GET", "/api/sd" + self.enc(path), expect_json=False)

    def apps(self):
        return self.req("GET", "/api/apps")["apps"]


# ---------------------------------------------------------------- 接続
def find_port():
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    ps = [p.device for p in list_ports.comports() if p.vid == 0x303A]
    return ps[0] if len(ps) == 1 else None


def connect(a):
    ts = []
    port = a.port if a.port is not None else (find_port() if a.via in ("usb", "both", "auto") else None)
    if port and port != "none" and a.via in ("usb", "both", "auto"):
        try:
            ts.append(Usb(port))
        except Exception as e:
            if a.via == "usb": raise SystemExit("USB を開けません: %s" % e)
            print("USB は使いません（%s）" % e, file=sys.stderr)
    host = a.host or os.environ.get("SDCTL_HOST")
    pin = a.pin or os.environ.get("SDCTL_PIN")
    if host and pin and a.via in ("wifi", "both", "auto"):
        try:
            ts.append(Wifi(host, pin, a.http_port))
        except Exception as e:
            if a.via == "wifi": raise SystemExit("Wi-Fi につながりません: %s" % e)
            print("Wi-Fi は使いません（%s）" % e, file=sys.stderr)
    if not ts:
        raise SystemExit("使える経路がありません。--port（USB）か --host と --pin（Wi-Fi）を指定してください")
    if a.via == "both" and len(ts) < 2:
        raise SystemExit("--via both には USB と Wi-Fi の両方が要ります")
    return ts


# ---------------------------------------------------------------- 速さの測定・経路の選び方
def measure(transports, size, tag="bench"):
    """各経路で size バイトずつ並行に送って、経路ごとの MB/s と合計の MB/s を返す。/.bench/ に置いて消す"""
    data = os.urandom(size)
    res, lock = {}, threading.Lock()
    t0 = time.time()

    def work(t):
        s = time.time()
        p = "/.bench/%s_%s.bin" % (tag, t.name)
        t.put_bytes(p, data)
        with lock:
            res[t.name] = size / (time.time() - s) / 1e6
    ths = [threading.Thread(target=work, args=(t,)) for t in transports]
    [x.start() for x in ths]
    [x.join() for x in ths]
    total = size * len(transports) / (time.time() - t0) / 1e6
    for t in transports:
        try: t.rm("/.bench/%s_%s.bin" % (tag, t.name))
        except DevError: pass
    return res, total


def choose(ts, via, probe=262144, quiet=False):
    """使う経路の一覧を返す。auto は短い試し送りで、単独（USB・Wi-Fi）と併用の合計を比べて一番速いもの"""
    if via == "usb": return [t for t in ts if t.name == "usb"]
    if via == "wifi": return [t for t in ts if t.name == "wifi"]
    if via == "both" or len(ts) == 1: return ts
    single = {}
    for t in ts:
        r, _ = measure([t], probe, "p1")
        single[t.name] = r[t.name]
    _, both = measure(ts, probe, "p2")
    best_single = max(single, key=single.get)
    if not quiet:
        print("試し送り: " + "  ".join("%s %.2f MB/s" % (k, v) for k, v in single.items()) + "  併用 合計 %.2f MB/s" % both, file=sys.stderr)
    if both > single[best_single] * 1.15:   # 15% 以上伸びるときだけ併用（SD の書き込みが上限なら併用は効かない）
        if not quiet: print("併用します", file=sys.stderr)
        return ts
    if not quiet: print("%s を使います" % best_single, file=sys.stderr)
    return [t for t in ts if t.name == best_single]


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


def sync(a, ts):
    src = a.args[0]
    sd = "/" + a.args[1].strip("/")
    if not os.path.isdir(src): raise SystemExit("手元のフォルダがありません: " + src)
    lt = local_tree(src)
    lead = ts[0]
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
                h = lead.sha(sd + "/" + rel) if lead.name == "usb" else None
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
    use = choose(ts, a.via) if todo else ts[:1]
    print("経路: " + ", ".join(t.name for t in use), file=sys.stderr)
    # 大きいファイルから（最後に小さいファイルで 2 本の終わりがそろう）。manifest 的な物は最後（--last）
    last = set(a.last or [])
    order = sorted([x for x in todo if x[0] not in last], key=lambda x: -x[2]) + [x for x in todo if x[0] in last]
    q = queue.Queue()
    for x in order: q.put(x)
    done_bytes, done_files, errors = [0], [0], []
    lock = threading.Lock()
    t0 = time.time()
    newled = dict(ledger)

    def worker(t):
        while True:
            try: rel, p, size = q.get_nowait()
            except queue.Empty: return
            for attempt in (1, 2, 3):
                try:
                    t.put_file(sd + "/" + rel, p)
                    break
                except Exception as e:
                    if attempt == 3:
                        with lock: errors.append("%s: %s" % (rel, e))
                        break
                    time.sleep(0.5)
            else:
                continue
            with lock:
                done_bytes[0] += size; done_files[0] += 1
                newled[rel] = sha256_file(p)
    ths = [threading.Thread(target=worker, args=(t,)) for t in use]
    [x.start() for x in ths]
    while any(x.is_alive() for x in ths):
        time.sleep(1)
        el = time.time() - t0
        print("\r%d/%d 件  %.1f/%.1f MB  %.2f MB/s   " % (done_files[0], len(todo), done_bytes[0] / 1e6, total / 1e6, done_bytes[0] / 1e6 / max(el, .1)), end="", file=sys.stderr)
    print(file=sys.stderr)
    if a.delete_extra:
        for r in extra:
            try: lead.rm(sd + "/" + r); newled.pop(r, None)
            except DevError as e: errors.append("rm %s: %s" % (r, e))
    body = "".join("%s  %s\n" % (h, r) for r, h in sorted(newled.items()) if r in lt).encode()
    lead.put_bytes(sd + "/" + LEDGER, body)
    el = time.time() - t0
    print("送りました %d 件 %.1f MB を %.1f 秒（%.2f MB/s）。失敗 %d" % (done_files[0], done_bytes[0] / 1e6, el, done_bytes[0] / 1e6 / max(el, .1), len(errors)), file=sys.stderr)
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


def push_app(a, ts):
    id_, binp = a.args[0], a.args[1]
    size = os.path.getsize(binp)
    if size < 65536: raise SystemExit("app.bin が小さすぎます（64KB 未満）")
    meta = {"name": a.name or id_, "version": a.version or "1", "sha256": sha256_file(binp)}
    if a.description: meta["description"] = a.description
    if a.icon: meta["icon"] = icon_b64(a.icon)
    t = choose(ts, a.via, quiet=True)[0] if a.via != "auto" else ts[-1]
    t.put_file("/apps/%s/app.bin" % id_, binp)
    t.put_bytes("/apps/%s/app.json" % id_, json.dumps(meta, ensure_ascii=False).encode())
    print("登録しました /apps/%s（%d バイト sha256 %s…）" % (id_, size, meta["sha256"][:12]))
    if a.install:
        u = next((x for x in ts if x.name == "usb"), None)
        if not u: raise SystemExit("--install は USB が要ります")
        print(u.install(id_))


def bench(a, ts):
    size = a.size
    rows = []
    for t in ts:
        r, _ = measure([t], size, "b1")
        rows.append((t.name + " put", r[t.name]))
        data = os.urandom(size)
        t.put_bytes("/.bench/g.bin", data)
        s = time.time(); t.get_bytes("/.bench/g.bin"); rows.append((t.name + " get", size / (time.time() - s) / 1e6))
        t.rm("/.bench/g.bin")
    if len(ts) > 1:
        r, total = measure(ts, size, "b2")
        rows.append(("併用 put 合計（%s）" % " + ".join("%s %.2f" % (k, v) for k, v in r.items()), total))
    for k, v in rows: print("%-44s %6.2f MB/s" % (k, v))
    try: ts[0].rm("/.bench")
    except DevError: pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd")
    ap.add_argument("args", nargs="*")
    ap.add_argument("--port"); ap.add_argument("--host"); ap.add_argument("--pin"); ap.add_argument("--http-port", type=int, default=80)
    ap.add_argument("--via", default="auto", choices=["usb", "wifi", "both", "auto"])
    ap.add_argument("--name"); ap.add_argument("--version"); ap.add_argument("--description"); ap.add_argument("--icon")
    ap.add_argument("--install", action="store_true")
    ap.add_argument("--delete-extra", action="store_true"); ap.add_argument("--verify", action="store_true"); ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--last", nargs="*", help="sync で最後に送るファイル（SD のフォルダからの相対）")
    ap.add_argument("--size", type=int, default=1 << 20)
    ap.add_argument("-r", action="store_true")
    a = ap.parse_intermixed_args()
    ts = connect(a)
    first = ts[0]
    usb = next((t for t in ts if t.name == "usb"), None)
    c = a.cmd
    if c == "ls":
        d = a.args[0] if a.args else "/"
        for k, v in sorted(first.ls(d, a.r).items()): print(v, k)
    elif c == "put":
        t = choose(ts, a.via, quiet=True)[0] if a.via != "auto" else ts[-1]
        t.put_file(a.args[1], a.args[0]); print("OK")
    elif c == "get":
        open(a.args[1], "wb").write(first.get_bytes(a.args[0])); print("OK")
    elif c == "sha": print(first.sha(a.args[0]))
    elif c == "rm": first.rm(a.args[0]); print("OK")
    elif c == "mkdir": first.mkdir(a.args[0]); print("OK")
    elif c == "push-app": push_app(a, ts)
    elif c == "install":
        if not usb: raise SystemExit("USB が要ります")
        print(usb.install(a.args[0]))
    elif c == "boot":
        if not usb: raise SystemExit("USB が要ります")
        usb.boot(a.args[0]); print("OK")
    elif c == "apps":
        for p, s in sorted(first.ls("/apps", True).items()):
            if p.endswith("/app.json"):
                j = json.loads(first.get_bytes(p)); print(p.split("/")[2], j.get("name"), "v" + str(j.get("version")), (j.get("sha256") or "")[:12])
    elif c == "sync": sync(a, ts)
    elif c == "bench": bench(a, ts)
    else: ap.error("知らない命令: " + c)


if __name__ == "__main__":
    try:
        main()
    except DevError as e:
        sys.exit("エラー: %s" % e)
