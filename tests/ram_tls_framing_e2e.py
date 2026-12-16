#!/usr/bin/env python3
"""Loopback OpenSSL host integration, no real server or bearer."""
from contextlib import ExitStack
import socket, ssl, subprocess, sys, threading, time
from ram_tls_trusted_time_host import certificate, fd_path, DNS_NAME, LOOPBACK

def main():
    with ExitStack() as stack:
        cert,key=certificate(stack,"framing")
        untrusted,_=certificate(stack,"untrusted")
        context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(fd_path(cert),fd_path(key))
        now=int(time.time())+3
        ok=b"HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\nabc"
        def case(wire=ok, *, close=True, expected=0, send=True, ca=cert, dns=DNS_NAME, utc=now, stalled=False):
            with socket.socket() as listener:
                listener.bind((LOOPBACK,0)); listener.listen(); listener.settimeout(1.3)
                got=[]
                def serve():
                    try:
                        conn,_=listener.accept()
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
                                for i in range(0,len(wire),3): tls.sendall(wire[i:i+3])
                                if close: tls.unwrap().close()
                    except OSError:
                        pass
                worker=threading.Thread(target=serve)
                worker.start()
                started=time.monotonic()
                run=subprocess.run([sys.argv[1],str(listener.getsockname()[1]),fd_path(ca),dns,str(utc)],
                                   check=False,timeout=2,pass_fds=(ca,))
                elapsed=time.monotonic()-started
                worker.join(timeout=2)
                assert not worker.is_alive()
                assert run.returncode==expected,(run.returncode,expected)
                assert any(b"Bearer synthetic-only\r\n" in g for g in got)==send
                assert elapsed<1.7
        case()
        case(ok[:-1],expected=6)
        case(ok+b"d",expected=6)
        case(close=False,expected=6)
        case(ok.replace(b"Connection:",b"Location: /other\r\nConnection:"),expected=6)
        case(ca=untrusted,expected=4,send=False)
        case(dns="wrong.invalid",expected=4,send=False)
        case(utc=now-60,expected=4,send=False)
        case(utc=now+172800,expected=4,send=False)
        case(utc=0,expected=2,send=False)
        case(stalled=True,expected=4,send=False)
    print("PASS: 11 real-TLS framing/deadline cases, synthetic bearer after verified handshake only")

if __name__=="__main__":
    main()
