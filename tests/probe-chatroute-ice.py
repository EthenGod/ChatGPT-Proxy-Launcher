# SPDX-License-Identifier: GPL-3.0-only
"""Opt-in loopback ICE test with aioice 0.10.2 and an isolated local SOCKS5 core."""
import argparse
import asyncio
import copy
import os
from pathlib import Path
import socket
import struct
import subprocess

import aioice

LOCAL = "127.0.0.1"
IP = socket.inet_aton(LOCAL)


class Gateway(asyncio.DatagramProtocol):
    """Stand in for WinDivert. Only exchange packets with the two test sockets."""

    def __init__(self, client, server, destination=IP):
        self.client = client
        self.server = server
        self.worker = None
        self.destination = destination
        self.local = "::1" if len(destination) == 16 else LOCAL

    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        if addr[0] != self.local or self.worker is None or len(data) > 8192:
            return
        if addr[1] == self.client:
            size = 8 + len(data)
            if self.local == LOCAL:
                header = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + size, 1, 0, 64, 17, 0, IP, self.destination)
            else:
                header = struct.pack("!IHBB16s16s", 6 << 28, size, 17, 64,
                                     socket.inet_pton(socket.AF_INET6, self.local), self.destination)
            header += struct.pack("!HHHH", self.worker, self.server, size, 0)
            self.transport.sendto(header + data, (self.local, self.worker, *addr[2:]))
        elif addr[1] == self.worker:
            self.transport.sendto(data, (self.local, self.client, *addr[2:]))


async def exercise(binary, port, a, b):
    for peer, other in ((a, b), (b, a)):
        peer.remote_username = other.local_username
        peer.remote_password = other.local_password
        await peer.gather_candidates()
        if len(peer.local_candidates) != 1 or peer.local_candidates[0].host != LOCAL:
            raise RuntimeError("Expected one loopback candidate")

    adapter = Gateway(a.local_candidates[0].port, b.local_candidates[0].port)
    gate, _ = await asyncio.get_running_loop().create_datagram_endpoint(lambda: adapter, local_addr=(LOCAL, 0))
    gateway = gate.get_extra_info("sockname")[1]
    proc = task = None
    try:
        proc = await asyncio.create_subprocess_exec(
            str(binary), "--rtc-ice", str(port), str(adapter.server), str(gateway),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW)
        adapter.worker = int(await asyncio.wait_for(proc.stdout.readline(), 3))
        target = copy.copy(b.local_candidates[0])
        target.port = gateway
        await a.add_remote_candidate(target)
        await a.add_remote_candidate(None)
        # B never receives A's candidate. It must learn the actual relay peer.
        async with asyncio.timeout(7):
            task = asyncio.gather(b.connect(), a.connect())
            await task
            peer = b._nominated[1].remote_candidate
            if (peer.type != "prflx" or peer.host != LOCAL or
                    peer.port in (adapter.client, gateway, adapter.worker)):
                raise RuntimeError("Expected a separate proxy endpoint")
            for length in (16, 512, 1200):
                request, response = os.urandom(length), os.urandom(length)
                await a.send(request)
                if await b.recv() != request:
                    raise RuntimeError("Outbound payload mismatch")
                await b.send(response)
                if await a.recv() != response:
                    raise RuntimeError("Inbound payload mismatch")
    finally:
        if task and not task.done():
            task.cancel()
            await asyncio.gather(task, return_exceptions=True)
        gate.close()
        if proc:
            proc.stdin.close()
            try:
                await asyncio.wait_for(proc.wait(), 3)
            except TimeoutError:
                proc.kill()
                await proc.wait()
    if proc.returncode:
        raise RuntimeError(f"Packet fixture failed ({proc.returncode})")
    print("PASS loopback ICE, bidirectional payloads,", (await proc.stdout.read()).decode().strip())


async def run(args):
    # This test must never enumerate real adapters or contact public STUN.
    aioice.ice.get_host_addresses = lambda *a, **kw: [LOCAL]
    a = aioice.Connection(ice_controlling=True, use_ipv6=False)
    b = aioice.Connection(ice_controlling=False, use_ipv6=False)
    try:
        await exercise(args.binary.resolve(strict=True), args.port, a, b)
    finally:
        await asyncio.gather(a.close(), b.close())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path, help="trusted packet-tests.exe built with -TestPackets")
    parser.add_argument("--port", type=int, required=True, help="isolated SOCKS5 port routing 127.0.0.1 locally")
    args = parser.parse_args()
    if not 0 < args.port <= 65535 or args.binary.name.lower() != "packet-tests.exe":
        parser.error("Expected packet-tests.exe and a valid local port")
    asyncio.run(run(args))
