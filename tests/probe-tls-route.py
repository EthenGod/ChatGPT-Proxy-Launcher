# SPDX-License-Identifier: GPL-3.0-only
"""Opt-in, credential-free smoke test. No listener, driver, global proxy or packet capture."""
import argparse
from pathlib import Path
import socket
import ssl
import subprocess
import time


SELECTOR = Path(__file__).resolve().parents[1] / "work" / "tls-route-tests.exe"


def read_exact(sock, count):
    data = bytearray()
    while len(data) < count:
        chunk = sock.recv(count - len(data))
        if not chunk:
            raise EOFError("proxy closed the connection")
        data.extend(chunk)
    return bytes(data)


def select(hello, host):
    result = subprocess.run([str(SELECTOR), "--socks-request"], input=hello,
                            stdout=subprocess.PIPE, timeout=4, check=True)
    # Check the selected destination independently before opening any socket.
    wanted = b"\x05\x01\x00\x03" + bytes([len(host)]) + host.encode("ascii") + b"\x01\xbb"
    if result.stdout != wanted:
        raise ValueError("unexpected SOCKS5 destination")
    return result.stdout


def connect(sock, request):
    sock.sendall(b"\x05\x01\x00")
    if read_exact(sock, 2) != b"\x05\x00":
        raise ConnectionError("expected a local SOCKS5 proxy without authentication")
    sock.sendall(request)
    reply = read_exact(sock, 4)
    if reply[:3] != b"\x05\x00\x00":
        raise ConnectionError("SOCKS5 CONNECT rejected")
    size = {1: 4, 4: 16}.get(reply[3])
    if reply[3] == 3:
        size = read_exact(sock, 1)[0]
    if not size:
        raise ValueError("invalid SOCKS5 reply")
    read_exact(sock, size + 2)


def probe(host, port, version):
    context = ssl.create_default_context()
    context.minimum_version = context.maximum_version = version
    incoming, outgoing = ssl.MemoryBIO(), ssl.MemoryBIO()
    tls = context.wrap_bio(incoming, outgoing, server_hostname=host)
    try:
        tls.do_handshake()
    except ssl.SSLWantReadError:
        hello = outgoing.read()
    else:
        raise ValueError("expected an initial handshake")
    request = select(hello, host)
    with socket.create_connection(("127.0.0.1", port), timeout=6) as sock:
        connect(sock, request)
        # Send exactly the flight inspected by the selector, without rewriting it.
        sock.sendall(hello)
        deadline = time.monotonic() + 12

        def exchange(operation):
            while time.monotonic() < deadline:
                try:
                    value = operation()
                except ssl.SSLWantReadError:
                    if outgoing.pending:
                        sock.sendall(outgoing.read())
                    chunk = sock.recv(16384)
                    if not chunk:
                        raise EOFError("TLS peer closed the connection")
                    incoming.write(chunk)
                else:
                    if outgoing.pending:
                        sock.sendall(outgoing.read())
                    return value
            raise TimeoutError("HTTPS probe exceeded deadline")

        exchange(tls.do_handshake)
        head = f"HEAD / HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n".encode("ascii")
        if exchange(lambda: tls.write(head)) != len(head):
            raise IOError("incomplete HEAD request")
        line = bytearray()
        while b"\r\n" not in line and len(line) < 512:
            chunk = exchange(lambda: tls.read(512))
            if not chunk:
                break
            line.extend(chunk)
        fields = line.split(b"\r\n", 1)[0].split()
        if len(fields) < 2 or not fields[0].startswith(b"HTTP/") or not fields[1].isdigit():
            raise ValueError("missing HTTP status")
        print(host, tls.version(), "certificate verified, HTTP", int(fields[1]), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--socks-port", type=int, required=True, help="SOCKS5 port on 127.0.0.1")
    args = parser.parse_args()
    if not 1 <= args.socks_port <= 65535:
        parser.error("invalid port")
    if not SELECTOR.is_file():
        parser.error("build work/tls-route-tests.exe first")
    failures = 0
    for target in ("chatgpt.com", "ab.chatgpt.com"):
        for protocol in (ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3):
            try:
                probe(target, args.socks_port, protocol)
            except (OSError, EOFError, ValueError, subprocess.SubprocessError) as error:
                print(target, protocol.name, type(error).__name__, flush=True)
                failures += 1
    raise SystemExit(1 if failures else 0)
