# 命令を順に送り、口が切れたら（deep sleep の再起動・アプリの起動）開き直して読み続ける。口は /dev/serial/by-id/… の名前で渡す（番号は変わる）。
# 使い方: python3 tools/seq.py <口> "launch chaosdiving" wait:11 "perf" wait:1
#   "until:<秒>:<返事>:<命令>" は、<返事> が来るまで <命令> を 3 秒ごとに送り直す（最大 <秒>。起動の時間が揺れるとき。例 until:60:T DIVE OK:t dive）
import serial,time,sys
port=sys.argv[1]; steps=sys.argv[2:]  # "wait:秒" or command
def op():
    while True:
        try: return serial.Serial(port,115200,timeout=0.05)
        except Exception: time.sleep(0.05)
s=op(); time.sleep(0.5); s.read(65536); out=b""
def pump(sec):
    global s,out
    end=time.time()+sec
    while time.time()<end:
        try: d=s.read(4096); out+=d
        except Exception:
            try: s.close()
            except: pass
            s=op()
for st in steps:
    if st.startswith("wait:"): pump(float(st[5:]))
    elif st.startswith("until:"):
        _,sec,want,cmd=st.split(":",3); end=time.time()+float(sec); mark=len(out)
        while time.time()<end and want.encode() not in out[mark:]:
            try: s.write((cmd+"\n").encode())
            except Exception: s=op()
            pump(3)
    else:
        try: s.write((st+"\n").encode())
        except Exception: s=op(); s.write((st+"\n").encode())
        pump(0.3)
print(out.decode(errors='replace'))
