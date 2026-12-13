#!/usr/bin/env python3
"""試しの命令 t shot の出力（seq.py の記録）から画面の写しを PNG にする。
使い方: shot2png.py <記録> <出力.png> [何番目の写しか（既定は最後）]
描く面は RGB565。M5GFX の面はバイトを入れ替えて持つ（上位が先）。"""
import base64, sys, zlib, struct
def png(path, w, h, rgb):
    raw = b''.join(b'\x00' + rgb[y*w*3:(y+1)*w*3] for y in range(h))
    ch = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + ch(b'IDAT', zlib.compress(raw, 6)) + ch(b'IEND', b''))
shots, cur = [], None
for line in open(sys.argv[1], errors='replace'):
    line = line.strip()
    if line.startswith('T SHOT ') and line != 'T SHOT END' and not line.startswith('T SHOT ERR'):
        w, h = map(int, line.split()[2:4]); cur = [w, h, []]
    elif line.startswith('S ') and cur: cur[2].append(line[2:])
    elif line == 'T SHOT END' and cur: shots.append(cur); cur = None
if not shots: sys.exit('写しがありません')
w, h, parts = shots[int(sys.argv[3]) if len(sys.argv) > 3 else -1]
data = b''.join(base64.b64decode(p) for p in parts)
if len(data) < w*h*2: sys.exit(f'足りません {len(data)}/{w*h*2}')
rgb = bytearray(w*h*3)
for i in range(w*h):
    v = data[2*i] << 8 | data[2*i+1]
    rgb[3*i] = (v >> 11 & 31) * 255 // 31; rgb[3*i+1] = (v >> 5 & 63) * 255 // 63; rgb[3*i+2] = (v & 31) * 255 // 31
png(sys.argv[2], w, h, bytes(rgb)); print(f'{sys.argv[2]} {w}x{h} ({len(shots)} 枚中)')
