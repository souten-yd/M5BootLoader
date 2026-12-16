#!/usr/bin/env python3
"""Loopback OpenSSL host integration, no real server or bearer."""
from contextlib import ExitStack
from dataclasses import replace
from ram_canonical_target import Target
import socket, ssl, subprocess, sys, threading, time, tempfile, struct, secrets
from pathlib import Path
from ram_tls_trusted_time_host import certificate, fd_path, DNS_NAME, LOOPBACK

def main():
    with ExitStack() as stack:
        root=Path(stack.enter_context(tempfile.TemporaryDirectory()))
        def run(*args): return subprocess.run(args,check=True,capture_output=True).stdout
        for name in ("key","other"): run("openssl","genpkey","-algorithm","ED25519","-out",str(root/name))
        der=run("openssl","pkey","-in",str(root/"key"),"-pubout","-outform","DER")
        assert der[:12]==bytes.fromhex("302a300506032b6570032100") and len(der)==44
        def sign(body, signer):
            (root/"body").write_bytes(body)
            return run("openssl","pkeyutl","-sign","-rawin","-inkey",str(root/signer),"-in",str(root/"body"))
        cert,key=certificate(stack,"framing")
        untrusted,_=certificate(stack,"untrusted")
        context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(fd_path(cert),fd_path(key))
        now=int(time.time())+3
        ok=b"HTTP/1.1 200 OK\r\nContent-Length: 1024\r\nConnection: close\r\n\r\n" + b"a"*1024
        def case(wire=ok, *, close=True, expected=0, send=True, ca=cert, dns=DNS_NAME, utc=now, stalled=False, substitute=None, signed_change=None):
            with socket.socket() as listener:
                listener.bind((LOOPBACK,0)); listener.listen(); listener.settimeout(1.3)
                got=[]
                dials=[]
                port=listener.getsockname()[1]
                pem=open(fd_path(ca)).read()
                configured=Target(1,bytes(range(32)),dns,socket.inet_aton(LOOPBACK),port,ssl.PEM_cert_to_DER_cert(pem))
                pin=replace(configured,**(substitute or {})).digest().hex()
                nonce=secrets.token_bytes(32)
                changes=signed_change or {}
                body=b"M5RTC01!"+bytes([changes.get("board",1)])+changes.get("nonce",nonce)+changes.get("target",configured.digest())
                body+=struct.pack(">QQQ",utc,utc,changes.get("lease",5000))
                sig=sign(body,changes.get("signer","key"))
                if changes.get("mutate_sig"): sig=bytes([sig[0]^1])+sig[1:]
                def serve():
                    try:
                        conn,_=listener.accept()
                        dials.append(1)
                        with conn:
                            conn.settimeout(1.4)
                            if stalled: time.sleep(1.1); return
                            with context.wrap_socket(conn,server_side=True) as tls:
                                buf=b""
                                while b"\r\n\r\n" not in buf and len(buf)<512:
                                    chunk=tls.recv(256)
                                    if not chunk: break
                                    buf+=chunk
                                got.append(buf)
                                for i in range(0,len(wire),37): tls.sendall(wire[i:i+37])
                                if close: tls.unwrap().close()
                    except OSError:
                        pass
                worker=threading.Thread(target=serve)
                worker.start()
                started=time.monotonic()
                run=subprocess.run([sys.argv[1],str(port),fd_path(ca),dns,configured.device.hex(),pin,der[12:].hex(),nonce.hex(),body.hex(),sig.hex()],
                                   check=False,timeout=2,pass_fds=(ca,))
                elapsed=time.monotonic()-started
                worker.join(timeout=2)
                assert not worker.is_alive()
                if substitute or signed_change: assert not dials and not got
                assert run.returncode==expected,(run.returncode,expected)
                assert any(b"Bearer synthetic-only\r\n" in g for g in got)==send
                if send: assert any(g.startswith(b"GET /api/v1/companion/device/apps/komugi/elf?board=stopwatch&sha256=") for g in got)
                assert elapsed<1.7
        case()
        case(ok[:-1]+b"z",expected=7)
        case(ok[:-1],expected=6)
        case(ok+b"d",expected=6)
        case(close=False,expected=6)
        case(ok.replace(b"Connection:",b"Location: /other\r\nConnection:"),expected=6)
        case(ca=untrusted,expected=4,send=False)
        case(dns="wrong.invalid",expected=4,send=False)
        case(utc=now-60,expected=4,send=False)
        case(utc=now+172800,expected=4,send=False)
        case(utc=0,expected=10,send=False)
        case(stalled=True,expected=4,send=False)
        for mutation in [dict(board=2),dict(device=b"z"*32),dict(sni="other.invalid"),
                         dict(ipv4=socket.inet_aton("127.0.0.2")),dict(port=1),dict(ca_der=b"different")]:
            case(expected=9,send=False,substitute=mutation)
        for changes in (dict(board=2),dict(nonce=b"x"*32),dict(target=b"y"*32),dict(lease=10),
                        dict(signer="other"),dict(mutate_sig=True)):
            case(expected=10,send=False,signed_change=changes)
        case(expected=11,send=False,signed_change=dict(lease=600))
    print("PASS: 12 TLS + 6 canonical no-dial + 7 signed no-dial; one-time envelope/lease, both TLS time bounds, dummy launch only")

if __name__=="__main__":
    main()
