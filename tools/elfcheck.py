#!/usr/bin/env python3
# ELF アプリの再配置が、OS の読み手（lib/elf_loader の esp_elf.c）が写す節の中を指しているかを確かめる（2026-12-14）。
# 足りない記号の照合を通っても、構築子を持つ静的な配列の初期化などで「節の外」を指す R_XTENSA_RELATIVE ができると、
# 実機の読み込みで "Can't map relative address" で止まる（Companion 0.6.0 の Buddy B[2]）。
# 使い方: elfcheck.py <app.elf> [-v]。外を指す物があれば 1 で終わる（elfapp.py がリンクの後に呼ぶ）
import sys, struct
from collections import Counter

LOAD = ('.text', '.data', '.rodata', '.data.rel.ro', '.bss', '.got.loc', '.preinit_array', '.init_array', '.fini_array', '.ctors', '.dtors')  # 読み手が写す節


def check(path):
    f = open(path, 'rb').read()
    shoff, = struct.unpack_from('<I', f, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', f, 0x2e)
    secs = []
    for i in range(shnum):
        n, t, fl, addr, off, size, link, info, al, es = struct.unpack_from('<10I', f, shoff + i * shentsize)
        secs.append([n, t, fl, addr, off, size])
    strs = secs[shstrndx]

    def nm(n):
        e = f.index(b'\0', strs[4] + n)
        return f[strs[4] + n:e].decode()
    for s in secs:
        s[0] = nm(s[0])
    ld = [s for s in secs if s[0] in LOAD]

    def where(a, end=False):
        for s in ld:
            if s[3] <= a < s[3] + s[5] or (end and a == s[3] + s[5]):
                return s[0]
        return None

    def word(a):
        for s in secs:
            if s[1] != 8 and s[2] & 2 and s[3] <= a < s[3] + s[5]:
                return struct.unpack_from('<I', f, s[4] + a - s[3])[0]
        return None
    types = Counter(); bad = []; badoff = []
    for s in secs:
        if s[1] != 4:   # SHT_RELA
            continue
        for o in range(s[4], s[4] + s[5], 12):
            off, info, add = struct.unpack_from('<IIi', f, o)
            t = info & 0xff; types[t] += 1
            if where(off) is None:
                badoff.append((hex(off), t))
            if t == 5:   # R_XTENSA_RELATIVE: 置き場の語が番地
                v = word(off)
                if v is None or where(v, True) is None:
                    bad.append((hex(off), hex(v) if v is not None else None))
    return types, badoff, bad


if __name__ == '__main__':
    types, badoff, bad = check(sys.argv[1])
    if '-v' in sys.argv:
        print('再配置の種類（番号: 数）:', dict(types))
    if badoff or bad:
        print('ELF の検査: 読み込む節の外を指す再配置があります。置き場 %d 件 %s・RELATIVE の先 %d 件 %s'
              '（構築子を持つ静的な配列などを疑う。AGENTS.md 3 章 2）' % (len(badoff), badoff[:8], len(bad), bad[:8]))
        sys.exit(1)
