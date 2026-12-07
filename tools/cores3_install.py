#!/usr/bin/env python3
"""M5Stack CoreS3 へランチャーを最初に置くための、PC 側の計画の道具（USB で配置し直す）。

役目（書き込みは自分では行わない。--dry-run が既定で、シリアルポートに触るコードはこのファイルに無い）:
  1. 実機から読んだ全体のバックアップ（16MB）から、今の各アプリの像を切り出す（先頭の見出しと各セグメントから像の長さを求める。launcher/src/image.h と同じ）。
  2. 新しい区画表を作る（src/ptable.h と同じ規則: 項目を offset の順・アプリは ota_0… に振り直し・MD5 の行つき。gen_esp32part.py とバイト単位で一致）。
     nvs・otadata・coredump は今の表と同じ位置・同じ大きさのまま。launcher（factory）を 0x10000 に置き、その後ろへアプリを 64KB 境界で詰める。
  3. 書くファイル（--out に作る）と、esptool の命令の一覧を出す。nvs と otadata の中身は書かない（otadata は消す命令だけ）。

アプリの像を新しい位置へ動かしてよい理由（64KB 境界ならどこでも動く）:
  - ESP32 のアプリの像は位置に依らない作り。像の中のセグメントは「仮想アドレス」で持ち、フラッシュの位置は持たない。ブートローダーが区画の先頭から
    MMU（64KB のページ単位）で IROM/DROM を写す。elf2image は「ファイル内の位置 mod 64KB ＝ 仮想アドレス mod 64KB」になるよう並べるので、
    区画の先頭が 64KB 境界ならどの境界でも同じ写し方になる（ESP-IDF の gen_esp32part.py も app 区画に 0x10000 の境界を強制する）。
  - 像の SHA-256 と検査値は像の中身だけにかかり、位置を含まない（フラッシュ暗号・セキュアブートは使っていない）。
  - 実行中の区画は esp_ota_get_running_partition が MMU の写しから区画表で引くので、表が正しければ名前も合う。
  - 例外（この道具では確かめられない）: アプリが区画の絶対位置を直書きしている場合（ソースのないコンパニオン）。実機で起動して確かめる。

ランチャーの台帳（NVS の p<offset>）へ「どのアプリか」を名乗らせる方法:
  nvs には書かない。各アプリの区画の最後の 4KB に 「CDID1|<id>|<版>\\n」を置く（seed_<名前>.bin）。像は区画の末尾に届かない（余裕 25% 以上＋この 4KB を確保）。
  ランチャーは最初の起動で、台帳に名乗りが無い区画のこの 4KB を読んで台帳へ写し、読んだら消す（src/main.cpp の readSeed）。
  アプリが launcher::begin() を呼べば同じ名乗りがアプリ自身で書かれるので、種が無くても最終的には揃う。

使い方（例）:
  python3 tools/cores3_install.py --backup cores3-full-16MB.bin --preset cores3-3apps --launcher .pio/build/cores3/firmware.bin --out out/c3 --port /dev/ttyACMx
標準ライブラリだけで動く（--verify-gen を付けると PlatformIO の gen_esp32part.py があれば表を突き合わせる）。
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile

FLASH = 16 * 1024 * 1024
ALIGN = 0x10000
TABLE_OFF, TABLE_SIZE = 0x8000, 0x1000
SEED_SIZE = 0x1000
MARGIN_PCT = 25
T_APP, T_DATA = 0x00, 0x01
ST_FACTORY, ST_OTA0 = 0x00, 0x10
LAUNCHER_OFF = 0x10000
LAUNCHER_SIZE = 0x2C0000
AREA_START = LAUNCHER_OFF + LAUNCHER_SIZE      # 0x2D0000（board.h の kArea と同じ）
AREA_END = 0xFF0000

# 今の CoreS3 の表（実機から読んだもの・2026-12-06）。--preset cores3-3apps
PRESET_3APPS_CSV = """
nvs,       data, nvs,     0x9000,   0x5000
otadata,   data, ota,     0xe000,   0x2000
app0,      app,  ota_0,   0x10000,  0x640000
app1,      app,  ota_1,   0x650000, 0x640000
app2,      app,  ota_2,   0xc90000, 0x360000
coredump,  data, coredump,0xff0000, 0x10000
"""
PRESET_IDS = {"app0": ("companion", "0"), "app1": ("splashbox", "0"), "app2": ("chaoswatch", "0")}


def round_up(v, a):
    return (v + a - 1) // a * a


def size_for(img_len, pct=MARGIN_PCT):
    """ptable.h の sizeFor と同じ: (像 + 25%) を 64KB へ切り上げ"""
    v = img_len + (img_len * pct + 99) // 100
    return max(round_up(v, ALIGN), ALIGN)


# ------------------------------------------------------------------ 像（image.h と同じ）
def image_length(data, max_len):
    """先頭の見出しと各セグメントの見出しから像の長さを求める。0 = 像ではない"""
    if max_len < 32 or len(data) < 24 or data[0] != 0xE9:
        return 0
    segs = data[1]
    if segs < 1 or segs > 16:
        return 0
    pos = 24
    for _ in range(segs):
        if pos + 8 > max_len or pos + 8 > len(data):
            return 0
        (ln,) = struct.unpack_from("<I", data, pos + 4)
        if ln > max_len or pos + 8 + ln > max_len:
            return 0
        pos += 8 + ln
    padded = (pos + 1 + 15) & ~15
    total = padded + (32 if data[23] else 0)
    return total if total <= max_len else 0


# ------------------------------------------------------------------ 区画表（ptable.h と同じ）
class Entry:
    def __init__(self, name, typ, sub, off, size, flags=0):
        self.name, self.type, self.sub, self.off, self.size, self.flags = name, typ, sub, off, size, flags

    def is_ota(self):
        return self.type == T_APP and 0x10 <= self.sub <= 0x1F


def parse_table_bin(b):
    out, md5ok = [], False
    h = hashlib.md5()
    for i in range(0, min(len(b), 0xC00), 32):
        e = b[i:i + 32]
        if len(e) < 32:
            break
        if e[0] == 0xEB and e[1] == 0xEB:
            if hashlib.md5(b"".join(b[j:j + 32] for j in range(0, i, 32))).digest() != e[16:32]:
                raise SystemExit("区画表の MD5 が合いません")
            md5ok = True
            break
        if e[0] == 0xFF and e[1] == 0xFF:
            break
        if e[0] != 0xAA or e[1] != 0x50:
            raise SystemExit("区画表の magic が違います")
        typ, sub, off, size = e[2], e[3], *struct.unpack_from("<II", e, 4)
        name = e[12:28].split(b"\0")[0].decode("ascii", "replace")
        (flags,) = struct.unpack_from("<I", e, 28)
        out.append(Entry(name, typ, sub, off, size, flags))
    if not md5ok:
        raise SystemExit("区画表に MD5 の行がありません（読めない表です）")
    return out


SUBTYPES = {"factory": 0x00, "test": 0x20, "nvs": 0x02, "ota": 0x00, "coredump": 0x03, "spiffs": 0x82}


def parse_table_csv(text):
    out = []
    for line in text.splitlines():
        line = line.split("#")[0].strip()
        if not line:
            continue
        f = [x.strip() for x in line.split(",")]
        name, typ, sub, off, size = f[0], f[1], f[2], int(f[3], 0), int(f[4], 0)
        t = T_APP if typ == "app" else T_DATA
        m = re.fullmatch(r"ota_(\d+)", sub)
        if m:
            s = ST_OTA0 + int(m.group(1))
        elif t == T_DATA and sub == "ota":
            s = 0x00
        else:
            s = SUBTYPES[sub]
        out.append(Entry(name, t, s, off, size))
    return out


def build_table(entries):
    """ESP-IDF 形式（gen_esp32part.py と同じ）: 項目を offset の順・最後に MD5 の行・残りは 0xFF"""
    es = sorted(entries, key=lambda e: e.off)
    body = b""
    for e in es:
        body += struct.pack("<2sBBII16sI", b"\xaa\x50", e.type, e.sub, e.off, e.size, e.name.encode("ascii"), e.flags)
    md5row = b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(body).digest()
    out = body + md5row
    return out + b"\xff" * (TABLE_SIZE - len(out))


def to_csv(entries):
    names = {0x00: "factory"}
    lines = []
    for e in sorted(entries, key=lambda e: e.off):
        if e.type == T_APP:
            sub = "factory" if e.sub == 0 else "ota_%d" % (e.sub - 0x10)
            lines.append("%s,app,%s,0x%x,0x%x," % (e.name, sub, e.off, e.size))
        else:
            sub = {0x02: "nvs", 0x00: "ota", 0x03: "coredump", 0x82: "spiffs"}[e.sub]
            lines.append("%s,data,%s,0x%x,0x%x," % (e.name, sub, e.off, e.size))
    return "\n".join(lines) + "\n"


# ------------------------------------------------------------------ 計画
def make_plan(backup, cur, launcher_size, ids, launcher_bin_len=None):
    notes = []
    fixed = {}
    for e in cur:
        if e.type == T_DATA and e.sub == 0x02:
            fixed["nvs"] = e
        elif e.type == T_DATA and e.sub == 0x00:
            fixed["otadata"] = e
        elif e.type == T_DATA and e.sub == 0x03:
            fixed["coredump"] = e
    for need in ("nvs", "otadata", "coredump"):
        if need not in fixed:
            raise SystemExit("今の表に %s がありません" % need)
    # 今のアプリの像
    apps = []
    for e in sorted(cur, key=lambda e: e.off):
        if e.type != T_APP:
            continue
        data = backup[e.off:e.off + e.size]
        ln = image_length(data, e.size)
        if ln == 0:
            notes.append("%s（0x%x）: 像ではない（空）ので置きません" % (e.name, e.off))
            continue
        apps.append((e, ln, bytes(data[:ln])))
    new = [fixed["nvs"], fixed["otadata"]]
    if launcher_bin_len is not None and launcher_bin_len > launcher_size:
        raise SystemExit("ランチャーの bin（0x%x）が factory の大きさ（0x%x）を超えます" % (launcher_bin_len, launcher_size))
    new.append(Entry("launcher", T_APP, ST_FACTORY, LAUNCHER_OFF, launcher_size))
    area_start = LAUNCHER_OFF + launcher_size
    cur_off = area_start
    placed = []
    for i, (e, ln, img) in enumerate(apps):
        size = size_for(ln)
        if size - ln < SEED_SIZE:     # 名乗りの 4KB を像の後ろに確保（余裕 25% で足りないほど小さいとき）
            size = round_up(ln + SEED_SIZE, ALIGN)
        ent = Entry("ota_%d" % i, T_APP, ST_OTA0 + i, cur_off, size)
        new.append(ent)
        placed.append((e, ent, ln, img))
        cur_off += size
    if cur_off > AREA_END:
        raise SystemExit("アプリが領域に入りません（0x%x > 0x%x）" % (cur_off, AREA_END))
    new.append(fixed["coredump"])
    # 検査（この道具の自己検査。host 試験でも同じことを ptable.h 側から確かめる）
    es = sorted(new, key=lambda e: e.off)
    for a, b in zip(es, es[1:]):
        if a.off + a.size > b.off:
            raise SystemExit("区画が重なっています: %s と %s" % (a.name, b.name))
    for e in new:
        if e.type == T_APP and (e.off % ALIGN or e.size % ALIGN):
            raise SystemExit("%s が 64KB 境界ではありません" % e.name)
        if e.off + e.size > FLASH:
            raise SystemExit("%s がフラッシュの外です" % e.name)
    for k in ("nvs", "otadata", "coredump"):
        o = fixed[k]
        n = [e for e in new if e.name == o.name][0]
        assert (n.off, n.size, n.sub) == (o.off, o.size, o.sub)
    return new, placed, notes


def seed_bytes(app_id, version):
    s = b"CDID1|%s|%s\n" % (app_id.encode(), version.encode())
    return s + b"\xff" * (SEED_SIZE - len(s))


def main(argv=None):
    ap = argparse.ArgumentParser(description="CoreS3 へランチャーを最初に置く計画（書き込みはしない）")
    ap.add_argument("--backup", required=True, help="実機から読んだ全体（16MB）")
    ap.add_argument("--table", help="今の区画表（CSV か 4KB の bin）。省略するとバックアップの 0x8000 を読む")
    ap.add_argument("--preset", choices=["cores3-3apps"], help="cores3-3apps = 今の 3 面の表（ota_0 コンパニオン・ota_1 SplashBox・ota_2 ChaosWatch）と、その名乗りの既定")
    ap.add_argument("--app", action="append", default=[], metavar="面=ID:版", help="例: app0=companion:0.3.0。名乗りの種を作る（台帳の最初の値）")
    ap.add_argument("--launcher", help="ランチャーの firmware.bin（CoreS3 版）")
    ap.add_argument("--launcher-size", type=lambda x: int(x, 0), default=LAUNCHER_SIZE)
    ap.add_argument("--out", help="書くファイルを置く場所（省略すると作らず、計画だけ出す）")
    ap.add_argument("--port", default="<PORT>", help="命令に入れるシリアルポート（この道具は開かない）")
    ap.add_argument("--esptool", default="esptool", help="命令に入れる esptool の呼び方")
    ap.add_argument("--dry-run", action="store_true", default=True, help="（既定・唯一の動き）計画だけ出す。この道具は書き込まない")
    ap.add_argument("--verify-gen", action="store_true", help="gen_esp32part.py で表を作り直してバイト単位で突き合わせる")
    a = ap.parse_args(argv)

    backup = open(a.backup, "rb").read()
    if len(backup) != FLASH:
        raise SystemExit("バックアップが 16MB ではありません（%d バイト）" % len(backup))
    if a.table:
        raw = open(a.table, "rb").read()
        cur = parse_table_bin(raw) if raw[:2] == b"\xaa\x50" else parse_table_csv(raw.decode())
        src = a.table
    elif a.preset == "cores3-3apps":
        cur = parse_table_csv(PRESET_3APPS_CSV)
        src = "preset cores3-3apps"
    else:
        cur = parse_table_bin(backup[TABLE_OFF:TABLE_OFF + TABLE_SIZE])
        src = "バックアップの 0x8000"
    ids = dict(PRESET_IDS) if a.preset == "cores3-3apps" else {}
    for s in a.app:
        k, v = s.split("=", 1)
        i, _, ver = v.partition(":")
        ids[k] = (i, ver or "0")
    lbin = None
    lpath = a.launcher
    if lpath:
        lbin = open(lpath, "rb").read()

    print("== 今の区画表（%s）" % src)
    for e in sorted(cur, key=lambda e: e.off):
        print("  %-9s %s sub=0x%02x off=0x%06x size=0x%06x" % (e.name, "app " if e.type == T_APP else "data", e.sub, e.off, e.size))
    new, placed, notes = make_plan(backup, cur, a.launcher_size, ids, len(lbin) if lbin else None)
    for n in notes:
        print("  注意: " + n)

    print("\n== 新しい区画表（%d 項目・nvs / otadata / coredump は今と同じ位置・大きさ）" % len(new))
    for e in sorted(new, key=lambda e: e.off):
        print("  %-9s %s sub=0x%02x off=0x%06x size=0x%06x  end=0x%06x" % (e.name, "app " if e.type == T_APP else "data", e.sub, e.off, e.size, e.off + e.size))
    table = build_table(new)
    csv = to_csv(new)
    print("  区画表 sha256 %s（%d バイト）" % (hashlib.sha256(table).hexdigest(), len(table)))
    free = AREA_END - max(e.off + e.size for e in new if e.type == T_APP)
    print("  アプリの領域 0x%x〜0x%x のうち空き 0x%x（%.2fMB）" % (a.launcher_size + LAUNCHER_OFF, AREA_END, free, free / 1048576))

    if a.verify_gen:
        gen = os.path.expanduser("~/.platformio/packages/framework-arduinoespressif32/tools/gen_esp32part.py")
        if not os.path.exists(gen):
            print("  gen_esp32part.py が見つからないので突き合わせは省略")
        else:
            with tempfile.TemporaryDirectory() as td:
                cp, bp = os.path.join(td, "t.csv"), os.path.join(td, "t.bin")
                open(cp, "w").write(csv)
                subprocess.run([sys.executable, gen, cp, bp], check=True, stdout=subprocess.DEVNULL)
                same = open(bp, "rb").read()[:TABLE_SIZE].ljust(TABLE_SIZE, b"\xff") == table
                print("  gen_esp32part.py との突き合わせ: %s" % ("バイト単位で一致" if same else "不一致!"))
                if not same:
                    raise SystemExit(2)

    print("\n== アプリの移し替え（像の長さ → 新しい区画）")
    files = [("partitions.bin", table, TABLE_OFF), ]
    for old, ent, ln, img in placed:
        print("  %-5s 0x%06x(像 %d バイト = 0x%x)  ->  %s 0x%06x（大きさ 0x%x・像の後ろの空き %d KB）" % (old.name, old.off, ln, ln, ent.name, ent.off, ent.size, (ent.size - ln) // 1024))
        files.append(("%s.bin" % old.name, img, ent.off))
        if old.name in ids:
            idv, ver = ids[old.name]
            files.append(("seed_%s.bin" % old.name, seed_bytes(idv, ver), ent.off + ent.size - SEED_SIZE))
            print("        名乗りの種: %s|%s を 0x%06x に置く" % (idv, ver, ent.off + ent.size - SEED_SIZE))
        else:
            print("        名乗りの種なし（--app %s=id:版 で付けられる。無ければ「不明のアプリ」。アプリが begin() を呼べば揃う）" % old.name)
    if lbin is not None:
        files.insert(0, ("launcher.bin", lbin, LAUNCHER_OFF))
        print("  launcher: %s（%d バイト）-> 0x%06x（大きさ 0x%x・余り %d KB）" % (os.path.basename(lpath), len(lbin), LAUNCHER_OFF, a.launcher_size, (a.launcher_size - len(lbin)) // 1024))
    else:
        print("  launcher: --launcher が無いので bin は未指定（表の大きさ 0x%x だけ決める）" % a.launcher_size)

    if a.out:
        os.makedirs(a.out, exist_ok=True)
        for name, data, _ in files:
            open(os.path.join(a.out, name), "wb").write(data)
        open(os.path.join(a.out, "partitions.csv"), "w").write(csv)
        print("\n== 用意したファイル（%s）" % a.out)
    else:
        print("\n== 用意するファイル（--out を付けると作る）")
    for name, data, off in files:
        print("  %-18s %9d バイト  sha256 %s  -> 0x%06x" % (name, len(data), hashlib.sha256(data).hexdigest()[:16], off))

    et = "%s --chip esp32s3 -p %s -b 921600" % (a.esptool, a.port)
    d = a.out or "<OUT>"
    last_end = max(e.off + e.size for e in new if e.type == T_APP and e.name != "launcher")
    print("\n== 命令の一覧（この道具は実行しない。上から順に。nvs 0x9000〜0xE000 は触らない・otadata は消すだけ）")
    print("# 0) 今の全体を読む（戻し用。最新のバックアップが無いなら必ず）")
    print("%s read_flash 0 0x1000000 backup-before-launcher.bin" % et)
    print("# 1) otadata を消す（次の起動を factory = ランチャーにする。中身は書かない）")
    print("%s erase_region 0xe000 0x2000" % et)
    print("# 2) アプリの領域を消す（古い像の残りを残さない）")
    print("%s erase_region 0x%x 0x%x" % (et, a.launcher_size + LAUNCHER_OFF, last_end - (a.launcher_size + LAUNCHER_OFF)))
    wr = ["%s write_flash --flash_mode keep --flash_freq keep --flash_size keep" % et]
    rank = lambda n: 3 if n == "partitions.bin" else (2 if n == "launcher.bin" else (1 if n.startswith("seed_") else 0))
    order = sorted(files, key=lambda f: rank(f[0]))   # アプリ → 名乗りの種 → ランチャー → 区画表
    for name, data, off in order:
        wr.append("  0x%x %s/%s" % (off, d, name))
    print("# 3) 書く（アプリ → 名乗りの種 → ランチャー → 区画表の順。区画表は最後）")
    print(" \\\n".join(wr))
    print("# 戻す（途中で止まった・動かないとき。USB の書き込みモードは CoreS3 のリセットボタンを長押し）")
    print("%s write_flash 0 backup-before-launcher.bin   # 手元の最新のバックアップへ" % et)
    print("# 区画表だけでなく、ランチャーが動かないアプリから戻すだけなら（アプリの像は残っている）: otadata を消す = 手順 1")
    return 0


if __name__ == "__main__":
    sys.exit(main())
