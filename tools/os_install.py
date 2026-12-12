#!/usr/bin/env python3
"""M5OS を機器へ入れる（ランチャーと全部のアプリを置き換える。docs/os.md 7 章）。

手順（決まりは docs/rules.md）:
  1. ポートを他が使っていないか（fuser）・機器の MAC が --mac と同じかを確かめる。
  2. 全体（16MB）のバックアップを読む（--backup のファイルが既にあれば読まない）。
  3. bootloader（0x0）・区画表（0x8000）・OS（ota_0）を書く。otadata を消す（次は ota_0 の OS が起動する）。
     ffat を消す（前の表のアプリの残りを FAT と読み違えないように。OS が最初の起動で作り直す）。nvs は触らない。
既定は --dry-run（命令を出すだけ）。--yes で書く。

使い方:
  python3 tools/os_install.py --board stopwatch --port /dev/ttyACM0 --mac aa:bb:.. --backup ~/backup/sw-full.bin [--yes]
"""
import argparse
import os
import shlex
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PIO_PY = os.path.expanduser("~/.platformio/penv/bin/python")
ESPTOOL = os.path.expanduser("~/.platformio/packages/tool-esptoolpy/esptool.py")

LAYOUT = {
    # 区画表（partitions/os_*.csv）と同じ値
    "stopwatch": {"otadata": (0x19000, 0x2000), "ota_0": 0x20000, "ffat": (0x920000, 0x6D0000)},
    "cores3": {"otadata": (0xE000, 0x2000), "ota_0": 0x10000, "ffat": (0x910000, 0x6E0000)},
}


def esptool(port, *args, baud=921600):
    return [PIO_PY, ESPTOOL, "--chip", "esp32s3", "--port", port, "--baud", str(baud), *args]


def run(cmd, dry):
    print("$ " + " ".join(shlex.quote(c) for c in cmd), flush=True)
    if dry:
        return ""
    r = subprocess.run(cmd, capture_output=True, text=True)
    sys.stdout.write(r.stdout[-2000:])
    if r.returncode != 0:
        sys.stderr.write(r.stderr[-2000:])
        raise SystemExit(f"失敗しました（{r.returncode}）")
    return r.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", required=True, choices=sorted(LAYOUT))
    ap.add_argument("--port", required=True)
    ap.add_argument("--mac", required=True, help="書く機器の MAC（小文字・コロン区切り）。違えば書かない")
    ap.add_argument("--backup", required=True, help="全体のバックアップの置き場（あれば読み直さない）")
    ap.add_argument("--build", help="ビルドの置き場（既定 .pio/build/os_<board>）")
    ap.add_argument("--keep-ffat", action="store_true", help="ffat を消さない（OS の入れ直しで、置いたアプリを残す）")
    ap.add_argument("--yes", action="store_true", help="実際に書く（無ければ命令を出すだけ）")
    a = ap.parse_args()
    dry = not a.yes
    lay = LAYOUT[a.board]
    b = a.build or os.path.join(ROOT, ".pio", "build", f"os_{a.board}")
    files = {n: os.path.join(b, n) for n in ("bootloader.bin", "partitions.bin", "firmware.bin")}
    for n, p in files.items():
        if not os.path.isfile(p):
            raise SystemExit(f"{p} がありません（tools/build_os.sh {a.board} を先に）")
    if os.path.getsize(files["firmware.bin"]) > 0x480000:
        raise SystemExit("OS が面（4.5MB）に入りません")
    with open(files["firmware.bin"], "rb") as f:
        img = f.read()
    mark = f"M5OS-SELF:1|{a.board}|".encode()
    if mark not in img:
        raise SystemExit(f"像に {mark!r} がありません（別の機種の像？）")

    # 1. ポートと MAC
    fu = subprocess.run(["fuser", a.port], capture_output=True, text=True)
    if fu.stdout.strip():
        raise SystemExit(f"{a.port} を使っているプロセスがあります: {fu.stdout.strip()}")
    out = subprocess.run(esptool(a.port, "read_mac", baud=115200), capture_output=True, text=True).stdout
    mac = next((l.split("MAC:")[1].strip().lower() for l in out.splitlines() if l.strip().startswith("MAC:")), "")
    print(f"機器の MAC: {mac}")
    if mac != a.mac.lower():
        raise SystemExit(f"MAC が違います（{mac} ≠ {a.mac}）。書きません")

    # 2. バックアップ
    if os.path.isfile(a.backup) and os.path.getsize(a.backup) == 0x1000000:
        print(f"バックアップは既にあります: {a.backup}")
    else:
        os.makedirs(os.path.dirname(os.path.abspath(a.backup)), exist_ok=True)
        run(esptool(a.port, "read_flash", "0", "0x1000000", a.backup), dry)
        if not dry and os.path.getsize(a.backup) != 0x1000000:
            raise SystemExit("バックアップの大きさが 16MB ではありません")

    # 3. 書く
    od_off, od_size = lay["otadata"]
    run(esptool(a.port, "erase_region", hex(od_off), hex(od_size)), dry)
    if not a.keep_ffat:
        ff_off, ff_size = lay["ffat"]
        run(esptool(a.port, "erase_region", hex(ff_off), hex(ff_size)), dry)
    run(esptool(a.port, "write_flash", "--flash_mode", "keep", "--flash_size", "keep",
                "0x0", files["bootloader.bin"], "0x8000", files["partitions.bin"], hex(lay["ota_0"]), files["firmware.bin"]), dry)
    print("書き込みました。" if not dry else "（--dry-run: 書いていません。--yes で書きます）")


if __name__ == "__main__":
    main()
