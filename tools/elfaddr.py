#!/usr/bin/env python3
"""M5OS で ELF アプリが落ちたとき、Backtrace の番地を ELF の関数と行へ引く。
使い方: elfaddr.py <app.elf.unstripped> <入口の番地（"[os] elf entry=0x…"）> <Backtrace の行 か 番地…>
OS の番地（OS の firmware.elf にあるもの）はそのまま出す（OS の側は addr2line -e .pio/build/os_<機種>/firmware.elf）。"""
import re, subprocess, sys, os
elf, entry = sys.argv[1], int(sys.argv[2], 16)
addrs = [int(a, 16) for a in re.findall(r'0x([0-9a-fA-F]{8})(?=:|\s|$)', ' '.join(sys.argv[3:]))]
tc = os.path.expanduser('~/.platformio/packages/toolchain-xtensa-esp-elf/bin/xtensa-esp32s3-elf-')
nm = subprocess.run([tc + 'nm', elf], capture_output=True, text=True).stdout
main = next(int(l.split()[0], 16) for l in nm.splitlines() if l.endswith(' app_main'))
off = entry - main
for a in addrs:
    v = a - off
    r = subprocess.run([tc + 'addr2line', '-pfiaC', '-e', elf, hex(v)], capture_output=True, text=True).stdout.strip()
    print('%08x -> %s' % (a, r))
