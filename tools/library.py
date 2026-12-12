"""M5OS のライブラリの一覧（os/library.txt）を読む部品。gen_keep.py・elfapp.py・libcheck.py が使う。"""
import os
import re
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MANIFEST = os.path.join(ROOT, 'os', 'library.txt')
SAFE = re.compile(r'^[A-Za-z_][A-Za-z0-9_.$]*$')


def _match(member, pat):
    """glob（* は / を越えない・** は越える）"""
    rx = ''
    i = 0
    while i < len(pat):
        if pat.startswith('**', i):
            rx += '.*'; i += 2
        elif pat[i] == '*':
            rx += '[^/]*'; i += 1
        elif pat[i] == '?':
            rx += '[^/]'; i += 1
        else:
            rx += re.escape(pat[i]); i += 1
    return re.fullmatch(rx, member) is not None


class Manifest:
    def __init__(self, path=MANIFEST):
        self.rules = []   # (動作 '+'/'-'/'app', glob, 理由)
        self.syms = []
        self.fonts = []
        for line in open(path, encoding='utf-8'):
            line = line.split('#', 1)[0].rstrip() if line.lstrip().startswith('#') else line.rstrip()
            p = line.split(None, 2)
            if not p:
                continue
            if p[0] in ('+', '-', 'app'):
                self.rules.append((p[0], p[1], p[2] if len(p) > 2 else ''))
            elif p[0] == 'sym':
                self.syms.append(p[1])
            elif p[0] == 'font':
                self.fonts.append(p[1])

    def decide(self, member):
        """部品の扱い: 'lib'（公開）・'app'（アプリが持ってよい）・None（書いていない＝入れない）・'-'（外すと明記）"""
        got = None
        for act, pat, _ in self.rules:
            if _match(member, pat):
                got = act
        return {'+': 'lib', 'app': 'app', '-': '-'}.get(got) if got else None

    def reason(self, member):
        r = ''
        for act, pat, why in self.rules:
            if _match(member, pat):
                r = why
        return r

    def font_symbols(self):
        return ['_ZN4lgfx2v15fonts%d%sE' % (len(f), f) for f in self.fonts]


def member_name(obj_path, build_dir, member=''):
    """.o の道か書庫の部品を、一覧で使う名前にする"""
    if obj_path.endswith('.a'):
        return os.path.basename(obj_path) + ':' + member
    rel = os.path.relpath(obj_path, build_dir)
    return re.sub(r'^lib[0-9a-f]{3}/', '', rel)


def sources(build_dir, extra_archives):
    import glob
    objs = glob.glob(os.path.join(build_dir, 'lib*', '**', '*.o'), recursive=True)
    objs = [o for o in objs if '/elf_loader/' not in o]
    objs.append(os.path.join(build_dir, 'libFrameworkArduino.a'))
    return objs + list(extra_archives)


def defined_by_member(nm, path, build_dir):
    """(部品の名前, 記号, 型) を出す"""
    out = subprocess.run([nm, '-A', '--defined-only', '-g', path], capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split(':')
        p = parts[-1].split()
        if len(p) != 3:
            continue
        member = parts[-2] if path.endswith('.a') and len(parts) >= 3 else ''
        yield member_name(path, build_dir, member), p[2], p[1]
