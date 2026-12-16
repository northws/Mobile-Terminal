"""Replay the Debian AVC client against a fragmented, local UMV1 peer."""
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile


# Test the real command parser and stream code without connecting to a gateway.
# Only connect(2) is replaced, by a connected socket inherited by the child.
source = r'''
#include <sys/socket.h>
#include <unistd.h>
#include <stdlib.h>
static int local_peer(int fd, const struct sockaddr *addr, socklen_t size) {
    (void)addr; (void)size;
    int peer = atoi(getenv("TEST_PEER"));
    int result = dup2(peer, fd);
    close(peer);
    return result < 0 ? -1 : 0;
}
#define connect local_peer
#include "uml-media.c"
'''


def read_exact(peer, count):
    data = bytearray()
    while len(data) < count:
        part = peer.recv(count - len(data))
        assert part, 'unexpected EOF'
        data.extend(part)
    return bytes(data)


def packet(data):
    return struct.pack('!I', len(data)) + data


def run(mode, data, inputs, outputs, *, invalid=False, oversized=False, report=False):
    args = [client, mode, '64', '64', '25']
    if mode == 'encode':
        args.append('800000')
    with tempfile.TemporaryFile() as stdin:
        stdin.write(data)
        stdin.seek(0)
        host, child = socket.socketpair()
        host.settimeout(3)
        fd = child.fileno()
        proc = subprocess.Popen(args, stdin=stdin, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                pass_fds=(fd,), env={**os.environ, 'TEST_PEER': str(fd),
                                                   'UML_VIDEO_OUTPUT': 'ahb' if report else 'canvas'})
        child.close()
        try:
            with host:
                header = struct.unpack('!6I', read_exact(host, 24))
                assert header == (0x554d5631, {'encode': 1, 'decode': 2, 'play': 3, 'play-ahb': 5}[mode], 64, 64, 25,
                                  800000 if mode == 'encode' else 1000000)
                for b in packet(b'test-avc'):
                    host.sendall(bytes([b]))
                for unit in inputs:
                    assert read_exact(host, 4 + len(unit)) == packet(unit)
                    host.sendall(packet(b''))  # Simulate a codec that buffers until EOS.
                if not invalid:
                    assert read_exact(host, 4) == packet(b'')
                    if oversized:
                        host.sendall(struct.pack('!I', (4 << 20) + 1))
                    else:
                        host.sendall(b''.join(map(packet, outputs)) + packet(b''))
                out, err = proc.communicate(timeout=4)
                assert (proc.returncode == 0) == (not invalid and not oversized), err
                assert out == (b'' if mode.startswith('play') and not report else b''.join(outputs))
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()


with tempfile.TemporaryDirectory() as tmp:
    client = Path(tmp) / 'client'
    subprocess.run(['cc', '-O2', '-Wall', '-Wextra', '-Werror', '-I', Path(__file__).parent,
                    '-x', 'c', '-', '-o', client], input=source.encode(), check=True)
    picture = bytes(range(256)) * 24
    first = bytes.fromhex('000000016742101e 00000168ad 000001658001 000001654001')
    second = bytes.fromhex('0000000109f0 000001060503 000001418011')
    run('decode', first + second, [first, second], [picture, picture])
    run('encode', picture * 2, [picture, picture], [first, second])
    run('play', first + second, [first, second], [struct.pack('!II', 2, 2)])
    run('play-ahb', first + second, [first, second], [struct.pack('!II', 2, 2)])
    run('play-ahb', first + second, [first, second], [struct.pack('!II', 2, 1)], report=True)
    run('play-ahb', first, [first], [], oversized=True)
    run('play', first, [first], [], oversized=True)
    run('decode', first, [first], [], oversized=True)
    run('decode', b'not Annex B', [], [], invalid=True)
    run('encode', picture[:-1], [], [], invalid=True)
    print('UMV1 framing, multiple slices, EOS drain and invalid media inputs passed.')
