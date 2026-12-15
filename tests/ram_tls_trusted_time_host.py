#!/usr/bin/env python3
"""Real local TLS control for trusted time independent from the system clock.

This does not run the MCU TLS stack or provision a timing/trust source.
"""
from contextlib import ExitStack
import os
import socket
import ssl
import subprocess
import threading
import time

DNS_NAME = "fixture.verified.invalid"
LOOPBACK = "127.0.0.1"


def openssl(*args, expected_success=True, deadline=8, fds=()):
    done = subprocess.run(["openssl", *map(str, args)], capture_output=True,
                          stdin=subprocess.DEVNULL, timeout=deadline, check=False, pass_fds=fds)
    assert (done.returncode == 0) == expected_success, done.stderr.decode(errors="replace")
    return done.stderr.decode(errors="replace")


def fd_path(fd):
    return f"/proc/self/fd/{fd}"


def certificate(stack, name):
    crt, key = os.memfd_create(f"{name}-crt"), os.memfd_create(f"{name}-key")
    stack.callback(os.close, crt)
    stack.callback(os.close, key)
    openssl("req", "-x509", "-nodes", "-newkey", "rsa:2048", "-days", "1",
            "-subj", f"/CN={DNS_NAME}", "-addext", f"subjectAltName=DNS:{DNS_NAME}",
            "-keyout", fd_path(key), "-out", fd_path(crt), fds=(crt, key))
    return crt, key


def stalled_handshake(ca, utc):
    with socket.socket() as blocked:
        blocked.bind((LOOPBACK, 0))
        blocked.listen()
        # Loopback accepts a SYN but has no TLS server, so the handshake cannot succeed.
        start = time.monotonic()
        try:
            openssl("s_client", "-brief", "-connect", f"{LOOPBACK}:{blocked.getsockname()[1]}",
                    "-servername", DNS_NAME, "-verify_hostname", DNS_NAME, "-verify_return_error",
                    "-CAfile", fd_path(ca), "-attime", utc, deadline=0.4, fds=(ca,))
        except subprocess.TimeoutExpired:
            assert time.monotonic() - start < 2.5
        else:
            raise AssertionError("stalled handshake did not time out")


def main():
    with ExitStack() as stack:
        crt, key = certificate(stack, "server")
        other_ca, _ = certificate(stack, "untrusted")
        now = int(time.time()) + 5  # Synthetic stand-in for independently supplied UTC.
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(fd_path(crt), fd_path(key))
        with socket.socket() as listener:
            listener.bind((LOOPBACK, 0))
            listener.listen()
            listener.settimeout(1)
            port = listener.getsockname()[1]
            stop = threading.Event()
            accepts = []

            def server():
                while not stop.is_set():
                    try:
                        conn, _ = listener.accept()
                    except TimeoutError:
                        continue
                    accepts.append(True)
                    with conn:
                        conn.settimeout(2)
                        try:
                            with tls.wrap_socket(conn, server_side=True) as encrypted:
                                encrypted.recv(1)
                        except (OSError, ssl.SSLError):
                            pass  # Negative cases terminate during handshake.

            worker = threading.Thread(target=server, daemon=True)
            worker.start()

            def handshake(ca, dns, utc, *, fails_with=""):
                if type(utc) is not int or utc <= 0:
                    raise ValueError("trusted UTC required before LAN connection")
                log = openssl("s_client", "-brief", "-connect", f"{LOOPBACK}:{port}",
                              "-servername", dns, "-verify_hostname", dns, "-verify_return_error",
                              "-CAfile", fd_path(ca), "-attime", utc, expected_success=not fails_with, fds=(ca,))
                if fails_with:
                    assert fails_with.lower() in log.lower(), log
                else:
                    assert "Verification: OK" in log, log

            try:
                for absent in (None, 0, False):
                    try:
                        handshake(crt, DNS_NAME, absent)
                    except ValueError:
                        pass
                    else:
                        raise AssertionError("absent trusted clock accepted")
                assert not accepts
                handshake(crt, DNS_NAME, now)
                handshake(crt, DNS_NAME, now - 60, fails_with="not yet valid")
                handshake(crt, DNS_NAME, now + 2 * 86400, fails_with="expired")
                handshake(crt, "different.invalid", now, fails_with="hostname mismatch")
                handshake(other_ca, DNS_NAME, now, fails_with="self-signed certificate")
            finally:
                stop.set()
                worker.join(timeout=4)
                assert not worker.is_alive()
        stalled_handshake(crt, now)
    print("PASS: diskless fixtures; missing UTC refused pre-connect; four real TLS mismatches; bounded stalled handshake")


if __name__ == "__main__":
    main()
