# SPDX-License-Identifier: GPL-3.0-only
"""Optional UDP tests through a local SOCKS5 port. Only --public chooses a public peer."""
import argparse
import asyncio
import base64
import contextlib
import datetime
import os
from pathlib import Path
import runpy
import socket
import statistics
import subprocess
import time

LOCAL = "127.0.0.1"
PUBLIC = {"google": ("8.8.8.8", "dns.google"), "cloudflare": ("1.1.1.1", "cloudflare-dns.com"),
          "adguard": ("94.140.14.14", "dns.adguard-dns.com")}
V6 = {"google": "2001:4860:4860::8888", "cloudflare": "2606:4700:4700::1111"}


@contextlib.asynccontextmanager
async def baseline(args, client, server, target):
    """Same peer and local SOCKS port without the ChatRoute packet fixture."""
    helpers = runpy.run_path(str(Path(__file__).with_name("probe-chatroute.py")))
    header = bytes(3) + helpers["address"](target, server)
    loop = asyncio.get_running_loop()
    with helpers["udp_relay"](args.port) as relay, socket.socket(args.family, socket.SOCK_DGRAM) as gate:
        gate.bind((args.local, 0))
        gate.connect((args.local, client))
        gate.setblocking(False)
        relay.setblocking(False)
        sent = received = 0

        async def forward():
            nonlocal sent
            while True:
                await loop.sock_sendall(relay, header + await loop.sock_recv(gate, 8192))
                sent += 1

        async def receive():
            nonlocal received
            while True:
                data = await loop.sock_recv(relay, 8192 + len(header))
                if data.startswith(header):
                    await loop.sock_sendall(gate, data[len(header):])
                    received += 1

        async with asyncio.TaskGroup() as group:
            up, down = group.create_task(forward()), group.create_task(receive())
            try:
                yield gate.getsockname()[1]
            finally:
                up.cancel()
                down.cancel()
                print(f"SOCKS-only sent={sent} received={received}", flush=True)


@contextlib.asynccontextmanager
async def bridge(args, client, server, mode, target=LOCAL):
    if args.baseline:
        async with baseline(args, client, server, target) as port:
            yield port, None
        return
    gateway_type = runpy.run_path(str(Path(__file__).with_name("probe-chatroute-ice.py")))["Gateway"]
    gate, adapter = await asyncio.get_running_loop().create_datagram_endpoint(
        lambda: gateway_type(client, server, socket.inet_pton(args.family, target)), local_addr=(args.local, 0))
    gateway = gate.get_extra_info("sockname")[1]
    proc = None
    try:
        proc = await asyncio.create_subprocess_exec(
            str(args.binary), mode, str(args.port), str(server), str(gateway), *(["--ipv6"] if args.ipv6 else []),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW)
        port = (await asyncio.wait_for(proc.stdout.readline(), 3)).strip()
        if not port.isdigit() or not 0 < int(port) <= 65535:
            raise RuntimeError("Packet fixture did not open its loopback port")
        adapter.worker = int(port)
        yield gateway, adapter.worker
    finally:
        gate.close()
        if proc:
            start = time.perf_counter()
            proc.stdin.close()
            try:
                await asyncio.wait_for(proc.wait(), 3)
            except TimeoutError:
                proc.kill()
                await proc.wait()
            if args.timing:
                print(f"packet fixture exit={(time.perf_counter() - start) * 1000:.1f} ms")
            status = (await proc.stdout.read()).decode().strip()
            print(status, flush=True)
    if proc.returncode:
        raise RuntimeError("Packet fixture failed")


def loop_certificate():
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec

    key = ec.generate_private_key(ec.SECP256R1())
    subject = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, "localhost")])
    now = datetime.datetime.now(datetime.timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(subject).issuer_name(subject)
            .public_key(key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(minutes=1))
            .not_valid_after(now + datetime.timedelta(minutes=5))
            .add_extension(x509.SubjectAlternativeName([x509.DNSName("localhost")]), False)
            .sign(key, hashes.SHA256()))
    return key, cert, cert.public_bytes(serialization.Encoding.PEM)


async def quic(args):
    from aioquic.asyncio import QuicConnectionProtocol, serve
    from aioquic.h3.connection import H3Connection
    from aioquic.h3.events import DataReceived, HeadersReceived
    from aioquic.quic.configuration import QuicConfiguration
    from aioquic.quic.connection import QuicConnection
    from aioquic.quic.events import ProtocolNegotiated
    from aioquic.quic.packet import QuicProtocolVersion

    class Http3(QuicConnectionProtocol):
        http = None
        request_id = None
        status = None

        def quic_event_received(self, event):
            if isinstance(event, ProtocolNegotiated):
                self.http = H3Connection(self._quic)
                self.body = bytearray()
                self.complete = asyncio.Event()
            if self.http:
                for frame in self.http.handle_event(event):
                    if not isinstance(frame, (HeadersReceived, DataReceived)) or frame.stream_id != self.request_id:
                        continue
                    if isinstance(frame, HeadersReceived):
                        self.status = dict(frame.headers).get(b":status", self.status)
                    elif len(self.body) + len(frame.data) <= 65535:
                        self.body.extend(frame.data)
                    else:
                        self.status = b"oversize"
                    if frame.stream_ended:
                        self.complete.set()

        async def query(self, name):
            import dns.message
            request = dns.message.make_query("example.com", "A")
            request.id = 0
            path = b"/dns-query?dns=" + base64.urlsafe_b64encode(request.to_wire()).rstrip(b"=")
            self.request_id = self._quic.get_next_available_stream_id()
            self.http.send_headers(self.request_id, [
                (b":method", b"GET"), (b":scheme", b"https"), (b":authority", name.encode()),
                (b":path", path), (b"accept", b"application/dns-message")], end_stream=True)
            self.transmit()
            await self.complete.wait()
            if self.status != b"200":
                raise RuntimeError(f"HTTP/3 status {self.status!r}")
            response = dns.message.from_wire(bytes(self.body))
            if not request.is_response(response) or response.rcode() or not response.answer:
                raise RuntimeError("DNS response mismatch")

    async def echo(reader, writer):
        msg = await reader.readexactly(4096)
        writer.write(msg)
        writer.write_eof()

    versions = [QuicProtocolVersion.VERSION_2 if args.v2 else QuicProtocolVersion.VERSION_1]
    service = udp = None
    try:
        if args.public:
            ip, host = PUBLIC[args.public]
            if args.ipv6:
                ip = V6[args.public]
            dest, mode = 443, "--quic-" + args.public
            cfg = QuicConfiguration(is_client=True, server_name=host, alpn_protocols=["h3"])
        else:
            ip, host, mode = args.local, "localhost", "--quic-loop"
            key, cert, trust = loop_certificate()
            alpn = ["chatroute-test"]
            server = QuicConfiguration(is_client=False, certificate=cert, private_key=key,
                                       alpn_protocols=alpn, supported_versions=versions)
            service = await serve(args.local, 0, configuration=server,
                                  stream_handler=lambda r, w: asyncio.create_task(echo(r, w)))
            dest = service._transport.get_extra_info("sockname")[1]
            cfg = QuicConfiguration(is_client=True, server_name=host, cadata=trust, alpn_protocols=alpn)
        cfg.supported_versions = versions
        client = (Http3 if args.public else QuicConnectionProtocol)(QuicConnection(configuration=cfg))
        udp, _ = await asyncio.get_running_loop().create_datagram_endpoint(
            lambda: client, local_addr=(args.local, 0))
        async with bridge(args, udp.get_extra_info("sockname")[1], dest, mode, ip) as (gate, _):
            try:
                async with asyncio.timeout(11):
                    start = time.perf_counter()
                    # Windows asyncio's proactor needs a full IPv6 sockaddr for UDP.
                    client.connect((args.local, gate, 0, 0) if args.ipv6 else (args.local, gate))
                    await client.wait_connected()
                    handshake = (time.perf_counter() - start) * 1000
                    if args.public:
                        await client.query(host)
                    else:
                        reader, writer = await client.create_stream()
                        sample = os.urandom(4096)
                        writer.write(sample)
                        writer.write_eof()
                        if await reader.readexactly(len(sample)) != sample:
                            raise RuntimeError("QUIC stream mismatch")
                if args.timing:
                    samples = []
                    async with asyncio.timeout(15):
                        for _ in range(20):
                            await asyncio.sleep(.05)
                            start = time.perf_counter()
                            await client.ping()
                            samples.append((time.perf_counter() - start) * 1000)
                    print(f"ms handshake={handshake:.1f} ping20 median={statistics.median(samples):.2f}"
                          f" p95={sorted(samples)[18]:.2f} max={max(samples):.2f}")
            finally:
                client.close()
                await asyncio.sleep(0.12)
        print("PASS SOCKS-only baseline" if args.baseline else "PASS ChatRoute", "QUIC",
              "v2" if args.v2 else "v1", "HTTP/3 200 DNS verified" if args.public else "4096 bytes")
    finally:
        if udp:
            udp.close()
        if service:
            service.close()


async def media(args):
    import math
    import re
    import struct

    import aioice
    from aiortc import (AudioStreamTrack, RTCBundlePolicy, RTCConfiguration,
                        RTCPeerConnection, RTCSessionDescription, VideoStreamTrack)
    from av import VideoFrame

    # No physical devices. Two distinct tones and a synthetic moving screen.
    class Tone(AudioStreamTrack):
        def __init__(self, hz):
            super().__init__()
            self.hz = hz

        async def recv(self):
            frame = await super().recv()
            frame.planes[0].update(b"".join(struct.pack("<h", int(8000 * math.sin(
                2 * math.pi * self.hz * (frame.pts + i) / frame.sample_rate))) for i in range(frame.samples)))
            return frame

    class Screen(VideoStreamTrack):
        async def recv(self):
            pts, time_base = await self.next_timestamp()
            frame = VideoFrame(640, 360, "yuv420p")
            frame.pts, frame.time_base = pts, time_base
            bright = (pts // 18000) % 2
            y, u, v = frame.planes
            line = bytes([208 if bright else 40]) * 320 + bytes([40 if bright else 208]) * (y.line_size - 320)
            y.update(line * y.height)
            for plane in (u, v):
                plane.update(b"\x80" * plane.buffer_size)
            return frame

    async def sound(track, frequency):
        samples = []
        for _ in range(60):
            frame = await track.recv()
            if frame.format.name != "s16" or frame.sample_rate != 48000:
                raise RuntimeError("Expected Opus PCM at 48 kHz")
            pcm = memoryview(frame.planes[0]).cast("h")
            samples.extend(pcm[:frame.samples * len(frame.layout.channels):len(frame.layout.channels)])
        values = samples[4800:]
        hz = sum(x <= 0 < y for x, y in zip(values, values[1:])) * 48000 / len(values)
        if max(values) < 500 or abs(hz - frequency) > 25:
            raise RuntimeError(f"Received wrong tone ({hz:.0f} Hz)")
        return round(hz)

    async def picture(track):
        changes, last = 0, None
        for _ in range(36):
            frame = await track.recv()
            if (frame.width, frame.height) != (640, 360):
                raise RuntimeError("Screen size mismatch")
            y = memoryview(frame.planes[0])
            if abs(y[80] - y[560]) < 90:
                raise RuntimeError("Screen pattern mismatch")
            state = y[80] > y[560]
            changes += last is not None and state != last
            last = state
        if changes < 3:
            raise RuntimeError("Screen did not change")
        return changes

    def candidate(pc):
        ice = pc.getTransceivers()[0].sender.transport.transport
        endpoints = ice.iceGatherer.getLocalCandidates()
        if len(endpoints) != 1 or endpoints[0].ip != LOCAL:
            raise RuntimeError("Expected one loopback candidate")
        return endpoints[0].port

    aioice.ice.get_host_addresses = lambda *a, **kw: [LOCAL]
    config = RTCConfiguration(iceServers=[], bundlePolicy=RTCBundlePolicy.MAX_BUNDLE)
    a, b = RTCPeerConnection(config), RTCPeerConnection(config)
    a.addTrack(Tone(440))
    a.addTrack(Screen())
    b.addTrack(Tone(660))
    try:
        await a.setLocalDescription(await a.createOffer())
        # The answering peer must learn the proxy source from its first ICE check.
        offer = re.sub(r"(?m)^a=(?:candidate:.*|end-of-candidates)\r?\n", "", a.localDescription.sdp)
        await b.setRemoteDescription(RTCSessionDescription(offer, "offer"))
        await b.setLocalDescription(await b.createAnswer())
        sender, receiver = candidate(a), candidate(b)
        async with bridge(args, sender, receiver, "--rtc-ice") as (gate, worker):
            answer = re.sub(r"(?m)^(a=candidate:\S+ 1 udp \d+ 127\.0\.0\.1 )\d+",
                            lambda m: m[1] + str(gate), b.localDescription.sdp)
            if answer == b.localDescription.sdp:
                raise RuntimeError("No candidate rewritten")
            async with asyncio.timeout(12):
                await a.setRemoteDescription(RTCSessionDescription(answer, "answer"))
                incoming = {t.kind: t.receiver.track for t in b.getTransceivers()}
                tones = await asyncio.gather(sound(incoming["audio"], 440),
                                             sound(a.getTransceivers()[0].receiver.track, 660),
                                             picture(incoming["video"]))
                peer = b.getTransceivers()[0].receiver.transport.transport._connection._nominated[1].remote_candidate
                if peer.type != "prflx" or peer.host != LOCAL or peer.port in (sender, gate, worker):
                    raise RuntimeError("Expected a separate proxy endpoint")
                if any(pc.connectionState != "connected" for pc in (a, b)):
                    raise RuntimeError("WebRTC connection lost")
        print(f"PASS synthetic WebRTC audio {tones[0]}/{tones[1]} Hz, 36 screen frames, {tones[2]} changes")
    finally:
        await asyncio.gather(a.close(), b.close())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--port", type=int, required=True, help="Local SOCKS5 port")
    parser.add_argument("--public", choices=PUBLIC)
    parser.add_argument("--v2", action="store_true")
    parser.add_argument("--ipv6", action="store_true", help="QUIC to ::1 or a pinned IPv6 DNS endpoint")
    parser.add_argument("--timing", action="store_true", help="time QUIC setup and 20 PING acknowledgements")
    parser.add_argument("--baseline", action="store_true", help="compare QUIC via the same SOCKS5 port alone")
    parser.add_argument("--media", action="store_true", help="synthetic WebRTC audio and screen on loopback")
    args = parser.parse_args()
    args.binary = args.binary.resolve(strict=True)
    if not 1 <= args.port <= 65535 or args.binary.name.lower() != "packet-tests.exe":
        parser.error("Expected packet-tests.exe and a valid proxy port")
    if args.media and (args.public or args.v2 or args.timing or args.baseline or args.ipv6):
        parser.error("Use --media on its own")
    if args.ipv6 and args.public and args.public not in V6:
        parser.error("IPv6 public tests support google and cloudflare only")
    args.local = "::1" if args.ipv6 else LOCAL
    args.family = socket.AF_INET6 if args.ipv6 else socket.AF_INET
    if args.baseline:
        args.timing = True
    try:
        asyncio.run(media(args) if args.media else quic(args))
    except (TimeoutError, OSError, RuntimeError, EOFError, ValueError, ExceptionGroup) as error:
        while isinstance(error, ExceptionGroup) and len(error.exceptions) == 1:
            error = error.exceptions[0]
        if isinstance(error, TimeoutError):
            raise SystemExit("FAIL timed out waiting for a response") from None
        raise SystemExit(f"FAIL {type(error).__name__}: {error}") from None


if __name__ == "__main__":
    main()
