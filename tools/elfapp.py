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
# OS に無いとき、アプリが自分の ELF に切り出して持ってよい部品は、os/library.txt の app の行が決める（状態も割り込みも持たない物だけ。docs/os.md 10 章）
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import library  # noqa: E402
# OS に無いフォントの「物」（lgfx::fonts::lgfxJapanGothic_28 など）は、lgfx_fonts.cpp の定義の行を読んで、アプリの中に作る（gen_fonts）。
# lgfx_fonts.cpp.o を丸ごと取ると、U8g2font の vtable が OS を指していて ld が内部エラーで落ちた（2026-12-12 SplashBox・Companion）。
# データ（lgfx_font_japan_gothic_28 など）は app の行の Fonts/ の部品から切り出す
FONT_RE = re.compile(r'^\s*const\s+(\w+)\s+(\w+)\s*=\s*\{\s*(\w+)\s*\}\s*;')
# アプリの既定の最適化は -O2（OS の旗の -Os を上書き。アプリは --flag=-Os で戻せる）。
# 2026-12-12 CoreS3 ChaosDiving 0.8.8 の潜水: -Os 174.7ms/コマ → -O2 150.6ms（+16%）。ELF は 39% 大きく、読み込みが 0.18 秒延びる
OPT = ['-O2']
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


def app_parts(env, nm, tool, prefix, work, missing):
    """足りない記号のうち、library.txt の app の部品にある物を ld -r --gc-sections で切り出す"""
    man = library.Manifest()
    build = os.path.join(ROOT, '.pio', 'build', env)
    tc = os.path.dirname(tool)
    srcs = library.sources(build, glob.glob(os.path.join(tc, 'xtensa-esp-elf', 'lib', 'esp32s3', 'no-rtti', 'libc.a')))
    want = set(missing)
    picked = {}   # 部品の名前 → .o の道
    xdir = os.path.join(work, 'appparts')
    for src in srcs:
        for member, sym, typ in library.defined_by_member(nm, src, build):
            if sym not in want or typ not in 'TDBRWVG' or member in picked or man.decide(member) != 'app':
                continue
            if src.endswith('.a'):
                os.makedirs(xdir, exist_ok=True)
                m = member.split(':', 1)[1]
                subprocess.run([os.path.join(tool, prefix + 'ar'), 'x', '--output', xdir, src, m], check=True)
                picked[member] = os.path.join(xdir, m)
            else:
                picked[member] = src
    # 事前ビルドの部品は -fPIC で作られていないので、番地を持つ（再配置のある）部品は共有の ELF に入れられない
    # （vtable などで「dynamic relocation in read-only section」になる。2026-12-12 Companion の MD5Builder）。
    # 入れられるのは再配置の無いデータ（フォントなど）だけ。コードの部品は、ソースをアプリと一緒に翻訳する（build_apps.sh）
    readelf = os.path.join(tool, prefix + 'readelf')
    for member, o in list(picked.items()):
        rel = [l for l in run([readelf, '-S', '-W', o]).splitlines() if '.rela.' in l and not any(k in l for k in ('.rela.debug', '.rela.xt', '.rela.eh_frame'))]
        if rel:
            sys.stderr.write('%s は番地を持つコードなので事前ビルドを入れられない。ソースをアプリと一緒に翻訳する（docs/os.md 10 章）\n' % member)
            del picked[member]
    if not picked:
        return []
    have = set()
    for o in picked.values():
        have.update(l.split()[-1] for l in run([nm, '--defined-only', '-g', o]).splitlines() if len(l.split()) == 3)
    take = [m for m in missing if m in have]
    part = os.path.join(work, 'appparts.o')
    run([os.path.join(tool, prefix + 'ld'), '-r', '--gc-sections'] + sum((['-u', t] for t in take), []) + ['-e', take[0]]
        + sorted(picked.values()) + ['-o', part])
    print('アプリが自分で持つ（library.txt の app・%s）: %s' % (', '.join(sorted(picked)), ', '.join(take[:12]) + (' …' if len(take) > 12 else '')))
    return [part]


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
    ap.add_argument('--app-id', default='', help='アプリの id。ELF の読み込み専用の領域に機種印 M5OS-APP:1|<id>|<機種>| を 1 つ置く（ControlDeck の目録が照合する）')
    ap.add_argument('srcs', nargs='+')
    a = ap.parse_args()
    m = metadata(a.env)
    cxx, cc = m['cxx_path'], m['cc_path']
    tool = os.path.dirname(cxx)
    prefix = os.path.basename(cxx)[:-len('g++')]
    defs = ['-D' + d for d in m['defines']] + ['-D' + d for d in a.defs]
    # アプリの -I を先に置く（2026-12-13）。OS の env の build の組には M5BootLoader 自身の shim/ が入っていて、後ろに置くと
    # アプリの shim/ の写しではなく、ビルドを走らせた checkout の shim/ を作業中のまま使っていた（本体の版と ELF で shim が違いうる）
    incs = ['-I' + os.path.abspath(i) for i in a.incs]
    for group in ('build', 'compatlib'):   # toolchain の組は渡さない（コンパイラ自身が知っている。渡すと picolibc のヘッダが混ざる）
        incs += ['-I' + i for i in m['includes'].get(group, [])]
    incs += ['-I' + os.path.join(ROOT, 'os'), '-I' + os.path.join(ROOT, 'shim')]
    # 途中の .o は出力の隣に置く（前は checkout の .pio/elfapp/<名前> の 1 か所で、同じ checkout で 2 人が同時に作ると上書きし合った）
    work = os.path.join(os.path.dirname(os.path.abspath(a.out)), '.obj-' + os.path.splitext(os.path.basename(a.out))[0])
    os.makedirs(work, exist_ok=True)
    objs = []
    for s in a.srcs:
        is_c = s.endswith('.c')
        raw_flags = m['cc_flags'] if is_c else m['cxx_flags']
        if isinstance(raw_flags, str): raw_flags = shlex.split(raw_flags)
        flags = [f for f in raw_flags if f not in DROP]
        o = os.path.join(work, os.path.basename(s) + '.o')
        run([cc if is_c else cxx] + flags + OPT + a.flags + APP_FLAGS + defs + incs + ['-c', os.path.abspath(s), '-o', o])
        objs.append(o)
    # 機種印（2026-12-19）: ControlDeck の ELF の目録（app/companion/elf_assets.py の validate）は、書き込みのない LOAD 領域に
    # `M5OS-APP:1|<id>|<機種>|\0` がちょうど 1 つあることを求める。アプリごとに書かせず、ここで全アプリに 1 か所で入れる。
    # 外へ見せる記号にして --gc-sections で消えないようにする（共有ライブラリの公開の記号は残る）
    board = a.env[3:] if a.env.startswith('os_') else ''
    if a.app_id:
        if not re.fullmatch(r'[a-z0-9_-]{1,12}', a.app_id) or board not in ('stopwatch', 'cores3'):
            sys.exit('機種印を作れません（id は小文字・数字・-・_ の 12 文字まで、env は os_stopwatch か os_cores3）: %s %s' % (a.app_id, a.env))
        msrc = os.path.join(work, 'm5os_app_mark.c')
        with open(msrc, 'w') as f:
            f.write('__attribute__((used, visibility("default"))) const char m5os_app_mark[] = "M5OS-APP:1|%s|%s|";\n' % (a.app_id, board))
        o = os.path.join(work, 'm5os_app_mark.c.o')
        raw_flags = m['cc_flags'] if not isinstance(m['cc_flags'], str) else shlex.split(m['cc_flags'])
        run([cc] + [f for f in raw_flags if f not in DROP] + ['-c', msrc, '-o', o])
        objs.append(o)
    raw = a.out + '.unstripped'
    os.makedirs(os.path.dirname(os.path.abspath(a.out)) or '.', exist_ok=True)
    nm = os.path.join(tool, prefix + 'nm')
    exp_path = os.path.join(ROOT, '.pio', 'build', a.env, 'exports.txt')
    exported = set(open(exp_path).read().split()) if os.path.exists(exp_path) else None
    # OS に無いデータ（フォントなど）は、アプリが自分の ELF に要る分だけ持つ:
    # 1 回目のリンクで足りない記号を出し、そのうち「持ってよい部品」（library.txt の app の行）にあるものだけを ld -r --gc-sections で切り出して足す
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
        if missing:
            extra = app_parts(a.env, nm, tool, prefix, work, missing)
    run([cxx] + LINK_FLAGS + objs + extra + ['-o', raw])
    run([os.path.join(tool, prefix + 'strip')] + STRIP_FLAGS + [raw, '-o', a.out])
    # 再配置が、OS の読み手が写す節の中を指すか（外を指すと実機の読み込みで止まる。2026-12-14 Companion 0.6.0）
    chk = subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'elfcheck.py'), a.out], capture_output=True, text=True)
    if chk.returncode != 0:
        sys.exit(chk.stdout.strip() or 'ELF の検査に失敗')
    if a.app_id:
        n = open(a.out, 'rb').read().count(b'M5OS-APP:1|')
        if n != 1:
            sys.exit('機種印が %d 個あります（1 つだけにする。アプリのソースに書いていないか）: %s' % (n, a.out))
    # 足りない記号を OS の表と比べる
    und = run([nm, '-D', '--undefined-only', a.out]).split()
    und = sorted({u for u in und if u != 'U'})
    if exported is not None:
        missing = [u for u in und if u not in exported]
        if missing:
            sys.stderr.write('OS のライブラリに無い記号 %d 件。置き場の判断は tools/libcheck.py --board <機種> %s（docs/os.md 10 章）:\n  %s\n'
                             % (len(missing), raw, '\n  '.join(missing[:80])))
            sys.exit(3)
    else:
        sys.stderr.write('注意: %s が無い（OS を tools/build_os.sh で先にビルドする）。照合しない\n' % exp_path)
    print('%s: %d B・外の記号 %d 件' % (a.out, os.path.getsize(a.out), len(und)))


if __name__ == '__main__':
    main()
