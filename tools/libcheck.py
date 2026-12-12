#!/usr/bin/env python3
"""アプリが要る記号を、M5OS のライブラリ（os/library.txt）と照らして、足りない物をどこへ置くかの判断の材料を出す。

使い方:
  libcheck.py --board stopwatch <app.elf.unstripped> [...]       アプリごとに、足りない記号と推奨の置き場
  libcheck.py --board stopwatch --usage <app.elf> [...]          ライブラリの部品ごとに、どのアプリが使うか（使われない部品を外す材料）

判断の決まりは docs/os.md 10 章。推奨は次の順で決める:
  1. OS が既に持っている（内蔵 RAM も flash も増えない）                     → ライブラリへ（sym を足す）
  2. 状態（.data/.bss）か割り込み・IRAM の物を持つ部品                        → ライブラリへ（アプリが写しを持つと二重になる・PSRAM のコードは割り込みで動かない）。
                                                                               ただし内蔵 RAM が増えるので、2 つ以上のアプリが使うときだけ。1 つならアプリを直す（ライブラリの別の道を使う）
  3. 状態を持たないコード                                                    → 2 つ以上のアプリが使い flash が 16KB 以下ならライブラリ、それ以外はアプリの ELF（app の行）
  4. データ（読むだけの表・フォント）が 16KB を超える                         → 素材（SD・ストリーミング。VLW のフォントなど）か、2 つ以上なら OS の flash（ライブラリ）
"""
import argparse
import collections
import glob
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import library  # noqa: E402

TC = os.path.expanduser('~/.platformio/packages/toolchain-xtensa-esp-elf')
NM = TC + '/bin/xtensa-esp32s3-elf-nm'
SIZE = TC + '/bin/xtensa-esp32s3-elf-size'
IDFL = os.path.expanduser('~/.platformio/packages/framework-arduinoespressif32-libs/esp32s3')
RTL = TC + '/xtensa-esp-elf/lib/esp32s3/no-rtti'


def candidates(board):
    mem = 'qio_opi' if board == 'stopwatch' else 'qio_qspi'
    arcs = glob.glob(IDFL + '/lib/*.a') + glob.glob(IDFL + '/%s/*.a' % mem)
    arcs += [RTL + '/libm.a', RTL + '/libc.a', RTL + '/libstdc++.a']
    arcs += glob.glob(TC + '/lib/gcc/xtensa-esp-elf/*/esp32s3/no-rtti/libgcc.a')[:1]
    return arcs


def member_costs(path, build):
    """部品ごとの {flash, ram（.data/.bss）, iram}（目安。部品の区画の名前から）"""
    out = subprocess.run([SIZE, '-A', path], capture_output=True, text=True).stdout
    costs = {}
    cur = None
    for line in out.splitlines():
        if ':' in line and '(ex' in line:
            name = line.split('(ex')[0].strip().rstrip(':').strip()
            cur = library.member_name(path, build, name.split()[0]) if path.endswith('.a') else library.member_name(path, build)
            costs[cur] = {'flash': 0, 'ram': 0, 'iram': 0}
            continue
        if line.endswith(':') and not path.endswith('.a'):
            cur = library.member_name(path, build)
            costs[cur] = {'flash': 0, 'ram': 0, 'iram': 0}
            continue
        p = line.split()
        if cur is None or len(p) < 2 or not p[1].isdigit():
            continue
        sec, sz = p[0], int(p[1])
        if sec.startswith(('.iram', '.text.') ) and sec.startswith('.iram'):
            costs[cur]['iram'] += sz
        elif sec.startswith(('.data', '.bss', '.dram', '.sbss', '.sdata')):
            costs[cur]['ram'] += sz
        elif sec.startswith(('.text', '.rodata', '.literal')):
            costs[cur]['flash'] += sz
    return costs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', required=True, choices=['stopwatch', 'cores3'])
    ap.add_argument('--usage', action='store_true')
    ap.add_argument('apps', nargs='+')
    a = ap.parse_args()
    build = os.path.join(library.ROOT, '.pio', 'build', 'os_' + a.board)
    exported = set(open(os.path.join(build, 'exports.txt')).read().split())
    in_os = set(l.split()[-1] for l in subprocess.run([NM, '--defined-only', '-g', os.path.join(build, 'firmware.elf')],
                                                   capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3)
    man = library.Manifest()
    owner = {}
    srcs = library.sources(build, candidates(a.board))
    for src in srcs:
        for member, sym, typ in library.defined_by_member(NM, src, build):
            if typ in 'TDBRWVG':
                owner.setdefault(sym, member)
    need = {}
    for app in a.apps:
        und = set(subprocess.run([NM, '-D', '--undefined-only', app], capture_output=True, text=True).stdout.split()) - {'U'}
        if not und:   # 取り除いていない ELF（.unstripped）
            und = set(l.split()[-1] for l in subprocess.run([NM, '--undefined-only', app], capture_output=True, text=True).stdout.splitlines() if l.strip())
        need[os.path.basename(app).split('.elf')[0]] = und
    if a.usage:
        by = collections.defaultdict(set)
        for app, und in need.items():
            for s in und:
                by[owner.get(s, '?')].add(app)
        lib_members = sorted({m for m in owner.values() if man.decide(m) == 'lib'})
        print('# ライブラリの部品ごとの利用（使うアプリの数・名前）')
        for m in lib_members:
            print('%d\t%s\t%s' % (len(by.get(m, ())), m, ','.join(sorted(by.get(m, ())))))
        return
    count = collections.Counter(s for und in need.values() for s in und)
    costs = {}
    for src in srcs:
        costs.update(member_costs(src, build))
    for app, und in need.items():
        miss = sorted(s for s in und if s not in exported)
        print('## %s: 足りない記号 %d 件' % (app, len(miss)))
        groups = collections.defaultdict(list)
        for s in miss:
            groups[owner.get(s, '(見つからない)')].append(s)
        for m, syms in sorted(groups.items()):
            c = costs.get(m, {'flash': 0, 'ram': 0, 'iram': 0})
            users = max(count[s] for s in syms)
            free = all(s in in_os for s in syms)
            act = man.decide(m)
            stateful = c['ram'] > 0 or c['iram'] > 0
            if free and users >= 2:
                rec = 'ライブラリへ（OS が既に持つ・費用 0・%d アプリ）: library.txt に sym を足す' % users
            elif free:
                rec = ('ライブラリへ足してよい（OS が既に持つ・費用 0）。ただし 1 アプリだけなので、OS の中の細部（lwip・netif などの内部）なら'
                       '公開せず、アプリをライブラリの道に揃える')
            elif act == 'app':
                rec = 'アプリの ELF へ（library.txt の app。elfapp.py が自動で入れる）'
            elif stateful:
                rec = ('ライブラリへ（状態か IRAM を持つ・%d アプリ）: 内蔵 RAM +%dB を確かめて足す' % (users, c['ram'] + c['iram'])) if users >= 2 \
                    else 'アプリを直す（状態か IRAM を持つ部品を 1 つのアプリのために入れない。ライブラリの別の道を使う）'
            elif c['flash'] > 16384 and c['flash'] > 4 * (c['ram'] + 1):
                rec = '素材へ（大きいデータ）か、2 つ以上のアプリならライブラリ'
            elif users >= 2 and c['flash'] <= 16384:
                rec = 'ライブラリへ（%d アプリ・flash %dB）' % (users, c['flash'])
            else:
                rec = 'アプリの ELF へ（library.txt に app の行を足す）'
            print('  [%s] flash %d・RAM %d・IRAM %d・%d アプリ・library.txt: %s\n    → %s\n    %s' % (
                m, c['flash'], c['ram'], c['iram'], users, act or '書いていない', rec, ' '.join(syms[:8]) + (' …' if len(syms) > 8 else '')))


if __name__ == '__main__':
    main()
