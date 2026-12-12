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
# OS の画面が既に使っているフォント（データは OS にあるので、公開しても大きさは増えない）と、小さい英数のフォント
KEEP_FONTS += ['lgfxJapanGothicP_%d' % n for n in (16, 20, 24, 28)] + ['DejaVu%d' % n for n in (9, 12, 18, 24, 40, 56, 72)]
# アプリが使う C++ の実行時の部品（libstdc++ の一部）と IDF の関数（2026-12-12 の既存アプリの ELF 化で足りなかったもの）
EXTRA_SYMS = ['_ZSt18_Rb_tree_decrementPKSt18_Rb_tree_node_base', '_ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base',
              '_ZSt18_Rb_tree_incrementPKSt18_Rb_tree_node_base', '_ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base',
              '_ZSt20_Rb_tree_black_countPKSt18_Rb_tree_node_baseS1_', '_ZSt20_Rb_tree_rotate_leftPSt18_Rb_tree_node_baseRS0_',
              '_ZSt21_Rb_tree_rotate_rightPSt18_Rb_tree_node_baseRS0_', '_ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_',
              '_ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_',
              '_Znwj', '_Znaj', '_ZdlPv', '_ZdaPv', '_ZdlPvj', '_ZdaPvj', '_ZnwjRKSt9nothrow_t', '_ZnajRKSt9nothrow_t',
              '__cxa_thread_atexit', '__cxa_guard_acquire', '__cxa_guard_release', '__cxa_guard_abort', '__cxa_pure_virtual',
              '_ZSt17__throw_bad_allocv', '_ZSt20__throw_length_errorPKc', '_ZSt24__throw_out_of_range_fmtPKcz',
              '_ZSt19__throw_logic_errorPKc', '_ZSt20__throw_out_of_rangePKc', '_ZSt25__throw_bad_function_callv',
              'esp_ota_get_partition_description', 'esp_ota_get_running_partition', 'esp_ota_get_app_description',
              'esp_ota_mark_app_valid_cancel_rollback', 'esp_core_dump_get_summary', 'esp_core_dump_image_erase',
              'esp_core_dump_image_get', 'http_method_str',
              '__atomic_exchange_1']   # newlib の stdatomic を丸ごと公開すると IRAM が 10KB 増える（12/12）。要る物だけ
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
    ap.add_argument('--libgcc', action='append', default=[], help='全部の記号を公開する補助の書庫（libgcc など）')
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
    syms.update(EXTRA_SYMS)
    for lib in a.libgcc:   # 算術の補助（__fixunsdfdi など。コンパイラが勝手に呼ぶ）と atomic（newlib の stdatomic）
        syms.update(defined(a.nm, lib))
    font_mangled = ['_ZN4lgfx2v15fonts%d%sE' % (len(f), f) for f in KEEP_FONTS]
    syms.update(font_mangled)
    with open(a.out, 'w') as f:
        for s in sorted(syms):
            f.write('-Wl,-u,%s\n' % s)
    print('keep: %d 記号（%d 個の部品）' % (len(syms), len(objs)))


if __name__ == '__main__':
    main()
