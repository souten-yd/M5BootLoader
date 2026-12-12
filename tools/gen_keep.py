#!/usr/bin/env python3
"""M5OS が公開する API の範囲（リンクに残す記号）を決める。出力はリンカへの応答ファイル（-Wl,-u,<記号> の行）。

OS が自分で使わない関数も、アプリのために残す。対象:
  - ライブラリ（lib*/ の M5Unified・M5GFX・Arduino のライブラリ）と Arduino の core の、全部の大域の記号
    ただし M5GFX のフォントのデータ（lgfx/Fonts/）と HDMI の部品は除く（大きい。フォントはアプリが要る分だけ自分で持つ）
  - OS に入れるフォント（KEEP_FONTS）
  - 数学（libm）の全部と、C の標準の関数の一部（LIBC_EXTRA）
  - ESP-IDF の基本の書庫（--idf。FreeRTOS・heap・タイマー・GPIO・I2S・LEDC・SPI・I2C・NVS・ログ）
使い方: gen_keep.py <build_dir> <out.rsp> --nm <nm> --libm <libm.a>
"""
import argparse
import glob
import os
import re
import subprocess

SAFE = re.compile(r'^[A-Za-z_][A-Za-z0-9_.$]*$')
SKIP_OBJ = ('/lgfx/Fonts/', 'Panel_M5HDMI')
# Arduino の core のうち公開しない部品: TinyUSB（31KB の内蔵 RAM。Serial は HWCDC で要らない）と Bluetooth（20KB の IRAM）。
# アプリの内蔵 RAM を空けるため（docs/os.md 3 章）。使うアプリが出たら、その時に考える
SKIP_MEMBER = ('USB.cpp.o', 'USBCDC.cpp.o', 'USBHost.cpp.o', 'USBMSC.cpp.o', 'FirmwareMSC.cpp.o', 'firmware_msc_fat.c.o',
               'esp32-hal-tinyusb.c.o', 'esp32-hal-bt.c.o')
# OS に入れるフォント（よく使う大きさ）。ほかの大きさ・明朝・efont はアプリが自分の ELF に持つ（tools/elfapp.py）
KEEP_FONTS = ['lgfxJapanGothic_%d' % n for n in (12, 16, 20, 24)]
LIBC_EXTRA = ['atof', 'atoi', 'atol', 'strtod', 'strtof', 'strtol', 'strtoul', 'strtoll', 'strtoull', 'atexit', 'qsort', 'bsearch',
              'abs', 'labs', 'div', 'rand', 'srand', 'random', 'srandom', 'snprintf', 'vsnprintf', 'sprintf', 'sscanf', 'printf',
              'puts', 'putchar', 'strcasecmp', 'strncasecmp', 'strstr', 'strchr', 'strrchr', 'strdup', 'strndup', 'strtok', 'strtok_r',
              'memmem', 'memchr', 'memcmp', 'memmove', 'memcpy', 'memset', 'strlen', 'strnlen', 'strcmp', 'strncmp', 'strcpy', 'strncpy',
              'strcat', 'strncat', 'strspn', 'strcspn', 'strpbrk', 'toupper', 'tolower', 'isalpha', 'isdigit', 'isspace', 'isxdigit',
              'time', 'gmtime_r', 'localtime_r', 'mktime', 'strftime', 'gettimeofday', 'malloc', 'calloc', 'realloc', 'free',
              'fopen', 'fclose', 'fread', 'fwrite', 'fseek', 'ftell', 'fflush', 'fprintf', 'fputs', 'fgets', 'remove', 'rename',
              'opendir', 'readdir', 'closedir', 'stat', 'mkdir', 'unlink']


def defined(nm, path):
    out = subprocess.run([nm, '-A', '--defined-only', '-g', path], capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split(':')   # 書庫: "<書庫>:<部品>:<値> <型> <記号>"・部品: "<部品>:<値> <型> <記号>"
        rest = parts[-1]
        member = parts[-2] if len(parts) >= 3 else ''
        if member in SKIP_MEMBER:
            continue
        p = rest.split()
        if len(p) == 3 and p[1] in 'TDBRWVG' and SAFE.match(p[2]) and not p[2].startswith(('__wrap_', '__real_')):
            yield p[2]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('build')
    ap.add_argument('out')
    ap.add_argument('--nm', required=True)
    ap.add_argument('--libm', required=True)
    ap.add_argument('--idf', action='append', default=[], help='公開する ESP-IDF の書庫（FreeRTOS・heap など）')
    a = ap.parse_args()
    syms = set()
    objs = glob.glob(os.path.join(a.build, 'lib*', '**', '*.o'), recursive=True)
    objs += glob.glob(os.path.join(a.build, 'libFrameworkArduino.a'))
    for o in objs:
        if any(s in o for s in SKIP_OBJ) or '/elf_loader/' in o:
            continue
        syms.update(defined(a.nm, o))
    # フォントの記号（lgfx::v1::fonts::*）は KEEP_FONTS だけ（lgfx_fonts.cpp の一覧が全部のフォントのデータを指していて、全部を残すと 12MB を超える）
    syms = {s for s in syms if not s.startswith('_ZN4lgfx2v15fonts')}
    # libm の fe*（浮動小数の環境）は libc にもあり、両方を残すと重なる
    syms.update(s for s in defined(a.nm, a.libm) if not s.startswith('fe'))
    for lib in a.idf:
        syms.update(defined(a.nm, lib))
    syms.update(LIBC_EXTRA)
    font_mangled = ['_ZN4lgfx2v15fonts%d%sE' % (len(f), f) for f in KEEP_FONTS]
    syms.update(font_mangled)
    with open(a.out, 'w') as f:
        for s in sorted(syms):
            f.write('-Wl,-u,%s\n' % s)
    print('keep: %d 記号（%d 個の部品）' % (len(syms), len(objs)))


if __name__ == '__main__':
    main()
