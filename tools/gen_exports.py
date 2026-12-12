#!/usr/bin/env python3
"""M5OS の firmware.elf から、ELF アプリへ見せる記号の表（アセンブラ）を作る。

使い方: gen_exports.py <firmware.elf> <out.S> <out.txt> [--nm <xtensa-…-nm>]
  out.S   … {名前の FNV-1a 32 ビット, 番地} をハッシュの順に並べた表 m5os_exports と件数 m5os_export_count。
            名前の文字列は持たない（13,000 件で約 360KB 減る）。ハッシュが重なる名前があればビルドを止める。
            番地はアセンブラの .word <記号> で書くので、2 回目のリンクで本当の番地が入る（1 回目の番地は使わない）。
  out.txt … 公開した名前の一覧（tools/elfapp.py が、アプリの足りない記号を調べるのに使う）。
"""
import argparse
import re
import subprocess
import sys

SAFE = re.compile(r'^[A-Za-z_][A-Za-z0-9_.$]*$')
# 表そのもの・リンカの印など、アプリに見せる意味が無いもの
SKIP_PREFIX = ('m5os_export', '.L', '__wrap_', '_binary_')


def fnv1a(s):
    """os/elfsym.cpp の hashName と同じ式（FNV-1a 32 ビット）"""
    h = 0x811c9dc5
    for b in s.encode():
        h = ((h ^ b) * 0x01000193) & 0xffffffff
    return h


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('elf')
    ap.add_argument('out_s')
    ap.add_argument('out_txt')
    ap.add_argument('--nm', default='xtensa-esp32s3-elf-nm')
    ap.add_argument('--only', help='公開する記号をこの応答ファイル（gen_keep.py の -Wl,-u,<記号>）の範囲に絞る＝ライブラリ（os/library.txt）だけを見せる')
    ap.add_argument('--runtime', action='append', default=[], help='OS が既に持っていれば公開する実行時の書庫（libstdc++・libc。コンパイラが勝手に呼ぶ物）')
    a = ap.parse_args()
    allow = None
    if a.only:
        allow = {l.strip()[len('-Wl,-u,'):] for l in open(a.only) if l.startswith('-Wl,-u,')}
        for lib in a.runtime:
            o = subprocess.run([a.nm, '--defined-only', '-g', lib], capture_output=True, text=True).stdout
            allow.update(p[2] for p in (l.split() for l in o.splitlines()) if len(p) == 3)
    out = subprocess.run([a.nm, '--defined-only', '-g', a.elf], check=True, capture_output=True, text=True).stdout
    names = set()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) != 3:
            continue
        _, typ, name = parts
        if typ not in 'TDBRWVAtdbr' or typ in 'tdbr':
            continue
        if not SAFE.match(name) or name.startswith(SKIP_PREFIX):
            continue
        if allow is not None and name not in allow:
            continue
        names.add(name)
    names = sorted(names, key=lambda s: s.encode())
    by_hash = {}
    for n in names:
        h = fnv1a(n)
        if h in by_hash:
            sys.exit('ハッシュが重なる: %s と %s（os/elfsym.cpp と同じ式を変えるか、片方を公開しない）' % (by_hash[h], n))
        by_hash[h] = n
    with open(a.out_s, 'w') as f:
        f.write('/* 生成物（tools/gen_exports.py）。手で直さない。 */\n')
        f.write('    .section .rodata.m5os_exports,"a"\n    .align 4\n')
        f.write('    .global m5os_export_count\nm5os_export_count:\n    .word %d\n' % len(names))
        f.write('    .global m5os_exports\nm5os_exports:\n')
        for h in sorted(by_hash):
            f.write('    .word 0x%08x, %s\n' % (h, by_hash[h]))
        f.write('    .word 0, 0\n')
    with open(a.out_txt, 'w') as f:
        f.write('\n'.join(names) + '\n')
    print('exports: %d' % len(names), file=sys.stderr)


if __name__ == '__main__':
    main()
