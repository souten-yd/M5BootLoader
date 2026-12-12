#!/usr/bin/env python3
"""M5OS が公開する API の範囲（リンクに残す記号）を、os/library.txt から決める。出力はリンカへの応答ファイル（-Wl,-u,<記号> の行）。
使い方: gen_keep.py <build_dir> <out.rsp> --nm <nm> --archive <libm.a> --archive <libgcc.a> --archive <libfreertos.a> ...
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import library  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('build')
    ap.add_argument('out')
    ap.add_argument('--nm', required=True)
    ap.add_argument('--archive', action='append', default=[], help='一覧が名前で選ぶ書庫（libm・libgcc・IDF の書庫）')
    a = ap.parse_args()
    man = library.Manifest()
    syms = set()
    members = set()
    for src in library.sources(a.build, a.archive):
        for member, sym, typ in library.defined_by_member(a.nm, src, a.build):
            if typ not in 'TDBRWVG' or not library.SAFE.match(sym) or sym.startswith(('__wrap_', '__real_')):
                continue
            if man.decide(member) == 'lib':
                syms.add(sym)
                members.add(member)
    # フォントの記号は font の行だけ（lgfx_fonts.cpp の物が全部のフォントのデータを指していて、全部を残すと 12MB を超える）
    syms = {s for s in syms if not s.startswith('_ZN4lgfx2v15fonts')}
    syms = {s for s in syms if not (s.startswith('fe') and len(s) < 16)}   # libm の fe*（libc にもあり重なる）
    syms.update(man.syms)
    syms.update(man.font_symbols())
    with open(a.out, 'w') as f:
        for s in sorted(syms):
            f.write('-Wl,-u,%s\n' % s)
    print('keep: %d 記号（ライブラリの部品 %d 個）' % (len(syms), len(members)))


if __name__ == '__main__':
    main()
