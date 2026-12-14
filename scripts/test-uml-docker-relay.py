#!/usr/bin/env python3
"""Opt-in, short-lived Docker Hub CONNECT relay for the UML device test."""
import asyncio
import subprocess
import sys

# Exact Docker Hub endpoints only. The daemon inside UML verifies TLS itself.
TARGETS = {
    'registry-1.docker.io:443',
    'auth.docker.io:443',
    'production.cloudflare.docker.com:443',
    'production.cloudfront.docker.com:443',
    'docker-images-prod.6aa30f8b08e16409b46e0173d6de2f56.r2.cloudflarestorage.com:443',
}


async def copy(reader, writer):
    while chunk := await asyncio.wait_for(reader.read(65536), 90):
        writer.write(chunk)
        await writer.drain()
    if writer.can_write_eof():
        writer.write_eof()


async def connect(reader, writer):
    peer = None
    try:
        header = await asyncio.wait_for(reader.readuntil(b'\r\n\r\n'), 5)
        request = header.split(b'\r\n', 1)[0].decode('ascii').split()
        if (len(request) != 3 or request[0] != 'CONNECT' or request[1] not in TARGETS
                or request[2] not in ('HTTP/1.0', 'HTTP/1.1')):
            writer.write(b'HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n')
            await writer.drain()
            print('Rejected non-Docker request', flush=True)
            return
        hostname = request[1].split(':')[0]
        remote, peer = await asyncio.wait_for(asyncio.open_connection(hostname, 443), 15)
        writer.write(b'HTTP/1.1 200 Connection established\r\n\r\n')
        await writer.drain()
        print(f'Docker Hub TLS tunnel to {hostname}', flush=True)
        await asyncio.gather(copy(reader, peer), copy(remote, writer))
    except (OSError, ValueError, asyncio.TimeoutError, asyncio.IncompleteReadError, asyncio.LimitOverrunError):
        if peer is None:
            writer.write(b'HTTP/1.1 502 Bad Gateway\r\nConnection: close\r\n\r\n')
    finally:
        if peer is not None:
            peer.close()
        writer.close()


async def main(adb, instrumentation_args):
    server = await asyncio.start_server(connect, '127.0.0.1', 0, limit=8192)
    async with server:
        local = server.sockets[0].getsockname()[1]
        port = int(subprocess.check_output([adb, 'reverse', 'tcp:0', f'tcp:{local}']))
        try:
            print(f'Optional Docker Hub relay via ADB on device port {port}', flush=True)
            proc = await asyncio.create_subprocess_exec(
                adb, 'shell', 'am', 'instrument', '-w', '-r', '-e', 'dockerRelayPort',
                str(port), *instrumentation_args)
            return await proc.wait()
        finally:
            subprocess.run([adb, 'reverse', '--remove', f'tcp:{port}'], check=True)


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit('Usage: test-uml-docker-relay.py ADB INSTRUMENTATION_ARGS ...')
    sys.exit(asyncio.run(main(sys.argv[1], sys.argv[2:])))
