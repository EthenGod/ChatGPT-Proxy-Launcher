# SPDX-License-Identifier: GPL-3.0-only
"""Opt-in checks of a local SOCKS5 or STUN tunnel port. No driver, login or direct fallback."""
import argparse
import contextlib
import ipaddress
import os
import select
import socket
import ssl
import struct
import subprocess
import time

LOCAL = "127.0.0.1"
QUIC_PROBE = r"""
$ErrorActionPreference='Stop'
if (![Net.Quic.QuicConnection]::IsSupported) { exit 3 }
$opts=[Net.Quic.QuicClientConnectionOptions]::new()
$opts.RemoteEndPoint=[Net.IPEndPoint]::new([Net.IPAddress]::Loopback, __PORT__)
$opts.DefaultStreamErrorCode=1
$opts.DefaultCloseErrorCode=1
$ssl=[Net.Security.SslClientAuthenticationOptions]::new()
$ssl.TargetHost='dns.google'
$ssl.ApplicationProtocols=[System.Collections.Generic.List[Net.Security.SslApplicationProtocol]]::new()
$ssl.ApplicationProtocols.Add([Net.Security.SslApplicationProtocol]::Http3)
$opts.ClientAuthenticationOptions=$ssl
$cancel=[Threading.CancellationTokenSource]::new(5500)
try {
    $c=[Net.Quic.QuicConnection]::ConnectAsync($opts,$cancel.Token).AsTask().GetAwaiter().GetResult()
    $ok=$c.NegotiatedApplicationProtocol.ToString() -eq 'h3'
    $null=$c.DisposeAsync().AsTask().GetAwaiter().GetResult()
    if (!$ok) { exit 4 }
} catch { exit 2 } finally { $cancel.Dispose() }
"""


def exact(sock, size):
    data = b""
    while len(data) < size:
        part = sock.recv(size - len(data))
        if not part:
            raise EOFError
        data += part
    return data


def address(host, port):
    try:
        ip = ipaddress.ip_address(host)
    except ValueError:
        value = bytes((3, len(host))) + host.encode("ascii")
    else:
        value = bytes((1 if ip.version == 4 else 4,)) + ip.packed
    return value + struct.pack("!H", port)


def negotiate(sock, command, destination):
    sock.sendall(b"\5\1\0")
    if exact(sock, 2) != b"\5\0":
        raise ValueError("no anonymous SOCKS5")
    sock.sendall(bytes((5, command, 0)) + destination)
    prefix = exact(sock, 4)
    if prefix[:3] != b"\5\0\0":
        raise ConnectionRefusedError
    kind = prefix[3]
    size = exact(sock, 1)[0] if kind == 3 else {1: 4, 4: 16}[kind]
    return exact(sock, size), struct.unpack("!H", exact(sock, 2))[0]


@contextlib.contextmanager
def udp_relay(port):
    with socket.create_connection((LOCAL, port), 4) as ctrl, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.bind((LOCAL, 0))
        host, dest = negotiate(ctrl, 3, address(*udp.getsockname()))
        if host not in (bytes(4), socket.inet_aton(LOCAL), bytes(16), bytes(15) + b"\1") or not dest:
            raise ValueError("unexpected relay address")
        udp.connect((LOCAL, dest))
        yield udp


def decode(data, port):
    if len(data) < 10 or data[:3] != bytes(3):
        return b""
    end = 5 + data[4] if data[3] == 3 else {1: 8, 4: 20}.get(data[3], 0)
    if not end or data[end:end+2] != struct.pack("!H", port):
        return b""
    return data[end+2:]


def binding():
    return struct.pack("!HHI", 1, 0, 0x2112A442) + os.urandom(12)


def matched(reply, request):
    if (len(reply) < 20 or reply[:2] != b"\1\1" or reply[4:20] != request[4:] or
            len(reply) != 20 + int.from_bytes(reply[2:4], "big")):
        return False
    # RFC 8489: require XOR-MAPPED-ADDRESS without logging the address.
    found = False
    pos = 20
    while pos < len(reply):
        if pos + 4 > len(reply):
            return False
        kind, size = struct.unpack_from("!HH", reply, pos)
        pos += 4
        if pos + size > len(reply):
            return False
        if kind == 0x0020:
            if size not in (8, 20) or {1: 8, 2: 20}.get(reply[pos+1]) != size:
                return False
            if reply[pos+2:pos+4] == request[4:6]:  # mapped port zero
                return False
            found = True
        pos += (size + 3) & ~3
    return found and pos == len(reply)


def check_binding(udp, prefix=b"", source_port=None):
    request = binding()
    for attempt in range(1, 4):
        udp.send(prefix + request)
        deadline = time.monotonic() + 2
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([udp], [], [], remaining)[0]:
                break
            msg = udp.recv(65535)
            if source_port is not None:
                msg = decode(msg, source_port)
            if matched(msg, request):
                return attempt
    return 0


def stun(port):
    with udp_relay(port) as udp:
        attempt = check_binding(udp, bytes(3) + address("stun.cloudflare.com", 3478), 3478)
        if attempt:
            return f"STUN success on attempt {attempt}"
        return "associated, no matching STUN response in 3 attempts"


def tunnel(port):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
        udp.bind((LOCAL, 0))
        udp.connect((LOCAL, port))
        return check_binding(udp)


def tcp(port, host, name):
    with socket.create_connection((LOCAL, port), 5) as sock:
        negotiate(sock, 1, address(host, 443))
        with ssl.create_default_context().wrap_socket(sock, server_hostname=name) as stream:
            if name == "turn.cloudflare.com":
                request = binding()
                stream.sendall(request)
                head = exact(stream, 20)
                reply = head + exact(stream, int.from_bytes(head[2:4], "big"))
                return f"{stream.version()}, STUN success={matched(reply, request)}"
            return f"{stream.version()}, certificate verified"


def quic(port):
    with udp_relay(port) as udp, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as local:
        local.bind((LOCAL, 0))
        code = QUIC_PROBE.replace("__PORT__", str(local.getsockname()[1]))
        header = bytes(3) + address("dns.google", 443)
        peer = None
        sent = received = 0
        with subprocess.Popen(["pwsh.exe", "-NoProfile", "-NonInteractive", "-Command", code],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as child:
            deadline = time.monotonic() + 10
            try:
                while child.poll() is None and time.monotonic() < deadline:
                    for sock in select.select([udp, local], [], [], .1)[0]:
                        if sock is local:
                            data, source = local.recvfrom(65535)
                            if source[0] == LOCAL and source == (peer or source) and sent < 64:
                                peer = source
                                udp.send(header + data)
                                sent += 1
                        else:
                            data = decode(udp.recv(65535), 443)
                            if peer and data and received < 128:
                                local.sendto(data, peer)
                                received += 1
            finally:
                if child.poll() is None:
                    child.terminate()
                result = child.wait()
        return f"h3={result == 0}, sent={sent}, received={received}, probe exit={result}"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--port", type=int, help="local SOCKS5 proxy")
    group.add_argument("--stun-listener", type=int, help="loopback UDP tunnel port, STUN Binding only")
    args = parser.parse_args()
    port = args.port if args.port is not None else args.stun_listener
    if not 0 < port <= 65535:
        parser.error("Invalid port")
    if args.stun_listener is not None:
        try:
            attempt = tunnel(port)
        except OSError as exc:
            print("STUN tunnel:", type(exc).__name__)
            raise SystemExit(1)
        print(f"STUN Binding succeeded on attempt {attempt}" if attempt else "No valid STUN Binding response")
        raise SystemExit(0 if attempt else 1)
    for title, fn, extra in [
        ("TLS IPv4", tcp, ("8.8.8.8", "dns.google")),
        ("TLS IPv6", tcp, ("2001:4860:4860::8888", "dns.google")),
        ("Meetings HTTPS", tcp, ("chatgpt.com", "chatgpt.com")),
        ("TURN TLS", tcp, ("turn.cloudflare.com", "turn.cloudflare.com")),
        ("STUN UDP", stun, ()), ("QUIC UDP", quic, ())
    ]:
        try:
            result = fn(args.port, *extra)
        except (OSError, EOFError, ValueError, KeyError) as problem:
            result = type(problem).__name__
        print(f"{title}: {result}", flush=True)
