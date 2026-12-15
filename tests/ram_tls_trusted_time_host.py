#!/usr/bin/env python3
"""Real local TLS control for trusted time independent from the system clock.

This does not run the MCU TLS stack or provision a timing/trust source.
"""
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import threading
import time

DNS_NAME = "fixture.verified.invalid"
LOOPBACK = "127.0.0.1"


def openssl(*args, expected_success=True, deadline=8):
    done = subprocess.run(["openssl", *map(str, args)], capture_output=True,
                          stdin=subprocess.DEVNULL, timeout=deadline, check=False)
    assert (done.returncode == 0) == expected_success, done.stderr.decode(errors="replace")
    return done.stderr.decode(errors="replace")


def certificate(tmp, name):
    crt, key = tmp / f"{name}.crt", tmp / f"{name}.key"
    openssl("req", "-x509", "-nodes", "-newkey", "rsa:2048", "-days", "1",
            "-subj", f"/CN={DNS_NAME}", "-addext", f"subjectAltName=DNS:{DNS_NAME}",
            "-keyout", key, "-out", crt)
    return crt, key


def main():
    with tempfile.TemporaryDirectory(prefix="ram-tls-proof-") as tmp:
        crt, key = certificate(Path(tmp), "server")
        other_ca, _ = certificate(Path(tmp), "untrusted")
        now = int(time.time()) + 5  # Synthetic stand-in for independently supplied UTC.
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(crt, key)
        with socket.socket() as listener:
            listener.bind((LOOPBACK, 0))
            listener.listen()
            listener.settimeout(1)
            port = listener.getsockname()[1]
            stop = threading.Event()

            def server():
                while not stop.is_set():
                    try:
                        conn, _ = listener.accept()
                    except TimeoutError:
                        continue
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
                log = openssl("s_client", "-brief", "-connect", f"{LOOPBACK}:{port}",
                              "-servername", dns, "-verify_hostname", dns, "-verify_return_error",
                              "-CAfile", ca, "-attime", utc, expected_success=not fails_with)
                if fails_with:
                    assert fails_with.lower() in log.lower(), log
                else:
                    assert "Verification: OK" in log, log

            try:
                handshake(crt, DNS_NAME, now)
                handshake(crt, DNS_NAME, now - 60, fails_with="not yet valid")
                handshake(crt, DNS_NAME, now + 2 * 86400, fails_with="expired")
                handshake(crt, "different.invalid", now, fails_with="hostname mismatch")
                handshake(other_ca, DNS_NAME, now, fails_with="self-signed certificate")
            finally:
                stop.set()
                worker.join(timeout=4)
                assert not worker.is_alive()
    print("PASS: fixed numeric peer and verified DNS SAN/CA/explicit UTC; all four mismatches refused")


if __name__ == "__main__":
    main()
