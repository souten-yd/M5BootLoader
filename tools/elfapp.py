#!/usr/bin/env python3
"""M5OS の ELF アプリを作る（OS と同じ旗・同じヘッダで翻訳し、共有の ELF としてリンクする）。

使い方: elfapp.py --env os_stopwatch --out out.elf src1.cpp [src2.cpp ...] [-I dir]
  - 旗・定義・include は `pio project metadata -e <env>`（OS の env）から取る。OS と同じヘッダで作らないと、構造体の形がずれる。
  - リンクは elf_loader の project_elf と同じ（-nostdlib -shared -fPIC -e app_main・gc・strip）。
  - 足りない記号（OS が公開していない）を、OS の表（.pio/build/<env>/exports.txt）と比べて止める。
"""
import argparse
import glob
import re
import json
import os
import shlex
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PIO = os.path.expanduser('~/.platformio/penv/bin/pio')

APP_FLAGS = ['-fPIC', '-fvisibility=hidden', '-fno-exceptions', '-fno-rtti', '-ffunction-sections', '-fdata-sections',
             '-fno-use-cxa-atexit', '-mtext-section-literals', '-DM5OS_ELF_APP=1']
# -mtext-section-literals: 定数（literal）を各関数の近くに置く。ELF のコードが 256KB を超えると、l32r が離れた .literal に届かず
# 「dangerous relocation: l32r: literal target out of range」でリンクが落ちた（2026-12-12 ChaosDiving 0.8.5）
LINK_FLAGS = ['-nostartfiles', '-nostdlib', '-fPIC', '-shared', '-e', 'app_main', '-Wl,--gc-sections',
              '-Wl,--strip-discarded', '-Wl,--no-undefined-version']
STRIP_FLAGS = ['--strip-unneeded', '--remove-section=.comment', '--remove-section=.xt.lit', '--remove-section=.xt.prop',
               '--remove-section=.xtensa.info']
# OS に無いとき、アプリが自分の ELF に切り出して持ってよい部品（データだけで、状態を持たないもの）
FALLBACK = ['lib*/M5GFX/lgfx/Fonts/**/*.o']
# OS に無いフォントの「物」（lgfx::fonts::lgfxJapanGothic_28 など）は、lgfx_fonts.cpp の定義の行を読んで、アプリの中に作る（gen_fonts）。
# lgfx_fonts.cpp.o を丸ごと取ると、U8g2font の vtable が OS を指していて ld が内部エラーで落ちた（2026-12-12 SplashBox・Companion）。
# データ（lgfx_font_japan_gothic_28 など）は FALLBACK の Fonts/ の部品から切り出す
FONT_RE = re.compile(r'^\s*const\s+(\w+)\s+(\w+)\s*=\s*\{\s*(\w+)\s*\}\s*;')
# Arduino の旗のうち、共有の ELF に合わないもの
DROP = {'-fno-pic', '-mfix-esp32-psram-cache-issue', '-fexceptions', '-frtti', '-Werror=all'}


def metadata(env):
    out = subprocess.run([PIO, 'project', 'metadata', '-e', env, '--json-output'], cwd=ROOT, check=True,
                         capture_output=True, text=True).stdout
    return json.loads(out[out.index('{'):])[env]


def font_defs(env):
    """lgfx_fonts.cpp の「const U8g2font 名前 = { データ };」の行から、名前 → (型, データ) を作る（データが 1 つの物だけ）"""
    src = glob.glob(os.path.join(ROOT, '.pio', 'libdeps', env, 'M5GFX', 'src', 'lgfx', 'v1', 'lgfx_fonts.cpp'))
    out = {}
    for line in open(src[0], errors='replace') if src else []:
        m = FONT_RE.match(line)
        if m and m.group(1) in ('U8g2font',):
            out[m.group(2)] = (m.group(1), m.group(3))
    return out


def gen_fonts(work, missing, defs):
    """足りないフォントの物を作る .cpp。作ったら、その名前の一覧も返す"""
    want = []
    for u in missing:
        m = re.match(r'^_ZN4lgfx2v15fonts(\d+)(\w+)E$', u)
        if m and m.group(2)[:int(m.group(1))] in defs:
            want.append(m.group(2)[:int(m.group(1))])
    if not want:
        return None, []
    path = os.path.join(work, 'fonts_gen.cpp')
    with open(path, 'w') as f:
        f.write('// tools/elfapp.py が作る（OS に無いフォントの物）\n#include <lgfx/v1/lgfx_fonts.hpp>\n')
        for n in want:
            f.write('extern "C" const uint8_t %s[];\n' % defs[n][1])
        f.write('namespace lgfx { inline namespace v1 { namespace fonts {\n')
        for n in want:
            f.write('__attribute__((visibility("hidden"))) extern const %s %s;\nconst %s %s = { %s };\n' % (defs[n][0], n, defs[n][0], n, defs[n][1]))
        f.write('}}}\n')
    return path, want


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(' '.join(shlex.quote(c) for c in cmd[:6]) + ' …\n' + r.stdout + r.stderr)
        sys.exit(r.returncode)
    return r.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--env', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('-I', dest='incs', action='append', default=[])
    ap.add_argument('-D', dest='defs', action='append', default=[], help='アプリだけの定義（例 -D CHAOS_STOPWATCH=1）')
    ap.add_argument('--flag', dest='flags', action='append', default=[], help='アプリだけの旗（例 --flag=-std=gnu++17）')
    ap.add_argument('srcs', nargs='+')
    a = ap.parse_args()
    m = metadata(a.env)
    cxx, cc = m['cxx_path'], m['cc_path']
    tool = os.path.dirname(cxx)
    prefix = os.path.basename(cxx)[:-len('g++')]
    defs = ['-D' + d for d in m['defines']] + ['-D' + d for d in a.defs]
    incs = []
    for group in ('build', 'compatlib'):   # toolchain の組は渡さない（コンパイラ自身が知っている。渡すと picolibc のヘッダが混ざる）
        incs += ['-I' + i for i in m['includes'].get(group, [])]
    incs += ['-I' + os.path.abspath(i) for i in a.incs] + ['-I' + os.path.join(ROOT, 'os'), '-I' + os.path.join(ROOT, 'shim')]
    work = os.path.join(ROOT, '.pio', 'elfapp', os.path.splitext(os.path.basename(a.out))[0])
    os.makedirs(work, exist_ok=True)
    objs = []
    for s in a.srcs:
        is_c = s.endswith('.c')
        raw_flags = m['cc_flags'] if is_c else m['cxx_flags']
        if isinstance(raw_flags, str): raw_flags = shlex.split(raw_flags)
        flags = [f for f in raw_flags if f not in DROP]
        o = os.path.join(work, os.path.basename(s) + '.o')
        run([cc if is_c else cxx] + flags + a.flags + APP_FLAGS + defs + incs + ['-c', os.path.abspath(s), '-o', o])
        objs.append(o)
    raw = a.out + '.unstripped'
    os.makedirs(os.path.dirname(os.path.abspath(a.out)) or '.', exist_ok=True)
    nm = os.path.join(tool, prefix + 'nm')
    exp_path = os.path.join(ROOT, '.pio', 'build', a.env, 'exports.txt')
    exported = set(open(exp_path).read().split()) if os.path.exists(exp_path) else None
    # OS に無いデータ（フォントなど）は、アプリが自分の ELF に要る分だけ持つ:
    # 1 回目のリンクで足りない記号を出し、そのうち「持ってよい部品」（FALLBACK）にあるものだけを ld -r --gc-sections で切り出して足す
    extra = []
    if exported is not None:
        run([cxx] + LINK_FLAGS + objs + ['-o', raw])
        und = set(run([nm, '-D', '--undefined-only', raw]).split()) - {'U'}
        missing = sorted(u for u in und if u not in exported)
        fsrc, fnames = gen_fonts(work, missing, font_defs(a.env))
        if fsrc:
            o = os.path.join(work, 'fonts_gen.cpp.o')
            raw_flags = m['cxx_flags'] if not isinstance(m['cxx_flags'], str) else shlex.split(m['cxx_flags'])
            run([cxx] + [f for f in raw_flags if f not in DROP] + a.flags + APP_FLAGS + defs + incs + ['-c', fsrc, '-o', o])
            objs.append(o)
            print('アプリが自分で持つフォント（OS に無い）: %s' % ', '.join(fnames))
            run([cxx] + LINK_FLAGS + objs + ['-o', raw])
            und = set(run([nm, '-D', '--undefined-only', raw]).split()) - {'U'}
            missing = sorted(u for u in und if u not in exported)
        fb_objs = []
        for pat in FALLBACK:
            fb_objs += glob.glob(os.path.join(ROOT, '.pio', 'build', a.env, pat), recursive=True)
        if missing and fb_objs:
            have = set()
            for o in fb_objs:
                have.update(l.split()[-1] for l in run([nm, '--defined-only', '-g', o]).splitlines() if len(l.split()) == 3)
            take = [m for m in missing if m in have]
            if take:
                part = os.path.join(work, 'fallback.o')
                ld = os.path.join(tool, prefix + 'ld')
                run([ld, '-r', '--gc-sections'] + sum((['-u', t] for t in take), []) + ['-e', take[0]] + fb_objs + ['-o', part])
                extra = [part]
                print('アプリが自分で持つ（OS に無い）: %s' % ', '.join(take))
    run([cxx] + LINK_FLAGS + objs + extra + ['-o', raw])
    run([os.path.join(tool, prefix + 'strip')] + STRIP_FLAGS + [raw, '-o', a.out])
    # 足りない記号を OS の表と比べる
    und = run([nm, '-D', '--undefined-only', a.out]).split()
    und = sorted({u for u in und if u != 'U'})
    if exported is not None:
        missing = [u for u in und if u not in exported]
        if missing:
            sys.stderr.write('OS が公開していない記号 %d 件（OS へ足すか、アプリで使わない）:\n  %s\n' % (len(missing), '\n  '.join(missing[:80])))
            sys.exit(3)
    else:
        sys.stderr.write('注意: %s が無い（OS を tools/build_os.sh で先にビルドする）。照合しない\n' % exp_path)
    print('%s: %d B・外の記号 %d 件' % (a.out, os.path.getsize(a.out), len(und)))


if __name__ == '__main__':
    main()
