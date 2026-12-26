#!/usr/bin/env python3
"""Regression for private display routes and idle CPU after a stream closes."""
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time


def guest_packet(port, flags, acknowledgement=0, sequence=None, payload=b"", window=65535, options=b""):
    # The BESS socket carries Ethernet packets. Display services use private gateway routes.
    ethernet = bytes.fromhex('020000000002 020000000001 0800')
    ip = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 40 + len(options) + len(payload), 1, 0, 64, 6, 0,
                     socket.inet_aton('10.0.2.15'), socket.inet_aton('10.0.2.2'))
    if sequence is None:
        sequence = 1 if flags == 2 else 2
    tcp = struct.pack('!HHIIBBHHH', 32000, port, sequence,
                      acknowledgement, (5 + len(options) // 4) << 4, flags, window, 0, 0)
    return ethernet + ip + tcp + options + payload


def check_forward(guest, port):
    with socket.create_connection(('127.0.0.1', port), timeout=3) as client:
        request = bytes(range(256)) * 640
        client.sendall(request)
        client.shutdown(socket.SHUT_WR)
        syn = guest.recv(2048)
        sport, dest, seq = struct.unpack_from('!HHI', syn, 34)
        assert dest == 32000 and syn[47] == 2 and syn[30:34] == socket.inet_aton('10.0.2.15')
        seq += 1
        # No request bytes until SYN/ACK and a nonzero receive window.
        guest.sendall(guest_packet(sport, 0x12, seq, 50, window=0))
        ack = guest.recv(2048)
        assert ack[47] == 16 and struct.unpack_from('!II', ack, 38) == (seq, 51)
        guest.sendall(guest_packet(sport, 16, seq, 51, window=4096))
        data = bytearray()
        while True:
            segment = guest.recv(2048)
            assert struct.unpack_from('!II', segment, 38) == (seq, 51)
            part = segment[54:]
            assert len(part) <= 1460
            data.extend(part)
            fin = segment[47] & 1
            seq += len(part) + fin
            guest.sendall(guest_packet(sport, 16, seq, 51, window=4096))
            if fin:
                break
        assert data == request
        # The peer that closed its write side must still receive this entire response.
        response = request[::-1]
        for start in range(0, len(response), 1400):
            chunk = response[start:start + 1400]
            last = start + len(chunk) == len(response)
            reply = guest_packet(sport, 17 if last else 16, seq, 51 + start, chunk)
            if not start:
                guest.sendall(reply)  # retransmission must not duplicate bytes
            guest.sendall(reply)
            expected = 51 + start + len(chunk) + last
            while True:
                ack = guest.recv(2048)
                assert ack[47] == 16
                if struct.unpack_from('!I', ack, 42)[0] == expected:
                    break
        assert client.makefile('rb').read() == response
        print('umnetx loopback forwarding handled conflicts, flow control, duplicate segments and half-close')


def check_dns(guest, resolver):
    # The first request is silent. The second returns a mismatched ID before
    # its actual answer. Neither case may consume the other's response.
    resolver.settimeout(1)
    guest.settimeout(1)
    requests = []
    for tid in (321, 999):
        query = struct.pack('!6H', tid, 0x0100, 1, 0, 0, 0) + bytes.fromhex('01780000010001')
        ip = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 28 + len(query), 1, 0, 64, 17, 0,
                         socket.inet_aton('10.0.2.15'), socket.inet_aton('10.0.2.3'))
        udp = struct.pack('!HHHH', 38001, 53, 8 + len(query), 0)
        guest.sendall(guest_packet(4050, 2)[:14] + ip + udp + query)
        received, peer = resolver.recvfrom(1024)
        assert received == query
        requests.append((query[:2] + bytes.fromhex('8180') + query[4:], peer))
    resolver.sendto(requests[0][0], requests[1][1])
    for reply, peer in reversed(requests):
        resolver.sendto(reply, peer)
        packet = guest.recv(2048)
        assert packet[23] == 17 and packet[42:] == reply
        assert struct.unpack_from('!HH', packet, 34) == (53, 38001)
    guest.settimeout(3)
    print('umnetx resolved concurrent DNS replies out of order and ignored an incorrect ID')


def check_udp_fairness(guest, port):
    # A QUIC packet without a reply used to suspend the whole relay for 5s.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as silent:
        silent.bind(('127.0.0.1', 0))
        silent.settimeout(1)
        destination = silent.getsockname()[1]
        payload = b'test'
        frame = guest_packet(port, 2)[:14] + struct.pack(
            '!BBHHHBBH4s4s', 0x45, 0, 28 + len(payload), 1, 0, 64, 17, 0,
            socket.inet_aton('10.0.2.15'), socket.inet_aton('127.0.0.1'))
        frame += struct.pack('!HHHH', 38000, destination, 8 + len(payload), 0) + payload
        guest.sendall(frame)
        data, peer = silent.recvfrom(1024)
        assert data == payload
        guest.settimeout(1)
        guest.sendall(guest_packet(4051, 2))
        assert guest.recv(2048)[47] & 4, 'UDP blocked the private display route'
        guest.sendall(frame)
        assert silent.recvfrom(1024) == (payload, peer), 'changed UDP source port'
        for response in (b'first', b'second'):
            silent.sendto(response, peer)
            packet = guest.recv(2048)
            assert packet[23] == 17 and packet[42:] == response
            assert struct.unpack_from('!HH', packet, 34) == (destination, 38000)
        guest.settimeout(3)
        print('umnetx handled private TCP during a silent UDP request and reused the UDP mapping')


def check_backpressure(guest):
    packet = guest_packet(4051, 2)
    guest.settimeout(3)
    for _ in range(1200):
        guest.sendall(packet)
    for _ in range(1200):
        assert guest.recv(2048)[47] & 4
    print('umnetx recovered after a burst of queued guest replies')


def cpu_seconds(process):
    fields = Path(f'/proc/{process.pid}/stat').read_text().split()
    return (int(fields[13]) + int(fields[14])) / os.sysconf('SC_CLK_TCK')


def exercise(process, listener, path, port, resolver, forward, status):
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as guest:
        guest.settimeout(3)
        for _ in range(100):
            if process.poll() is not None:
                raise RuntimeError('umnetx exited before accepting BESS')
            try:
                guest.connect(path)
                break
            except (FileNotFoundError, ConnectionRefusedError):
                time.sleep(0.02)
        else:
            raise TimeoutError('BESS listener missing')
        if port == 6000:
            assert status.read_text().splitlines() == [str(forward)]
            check_forward(guest, forward)
        if port == 4050:
            check_dns(guest, resolver)
            check_udp_fairness(guest, port)
        if port == 4052:
            check_backpressure(guest)
        disabled = 6000 if port == 4051 else 4051
        guest.sendall(guest_packet(disabled, 2))
        reset = guest.recv(2048)
        assert reset[47] & 4 and struct.unpack_from('!H', reset, 34)[0] == disabled, 'missing private route must reset'
        scale = port == 4052
        options = bytes([1, 3, 3, 7]) if scale else b""
        guest.sendall(guest_packet(port, 2, options=options))
        peer, _ = listener.accept()
        with peer:
            synack = guest.recv(2048)
            assert synack[47] & 0x12 == 0x12
            mss = 7560 if port in (4050, 4051, 4052, 4053) else 1460
            assert synack[46] >> 4 == (7 if scale else 6)
            if scale:
                assert synack[58:62] == bytes([1, 3, 3, 0])
            assert synack[54:58] == struct.pack('!BBH', 2, 4, mss)
            ack = (struct.unpack_from('!I', synack, 38)[0] + 1) & 0xffffffff
            guest.sendall(guest_packet(port, 16, ack, window=160 if scale else 65535))
            payload = bytes(range(256)) * 72
            peer.sendall(payload)
            peer.shutdown(socket.SHUT_WR)
            data = bytearray()
            largest = 0
            for _ in range(32):
                packet = guest.recv(8192)
                part = packet[34 + (packet[46] >> 4) * 4:]
                assert len(part) <= mss
                largest = max(largest, len(part))
                data.extend(part)
                if packet[47] & 1:
                    break
            else:
                raise AssertionError('missing FIN')
            assert data == payload and largest == mss
            # Keep the guest end open. POLLIN on the host FD is now permanent.
            before = cpu_seconds(process)
            time.sleep(0.8)
            elapsed = cpu_seconds(process) - before
            assert process.poll() is None and elapsed < 0.2, f'busy after EOF: {elapsed:.2f}s CPU'
            print(f'umnetx port {port} delivered data and FIN, idle CPU {elapsed:.2f}s in 0.8s')


with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as resolver:
    binary = Path(tmp) / 'umnetx'
    source = Path(tmp) / 'umnetx.cpp'
    shutil.copyfile(sys.argv[1], source)
    patch = Path(__file__).with_name('patch-umnetx.py')
    subprocess.run([sys.executable, patch, source], check=True)
    window_test = Path(tmp) / 'window-test'
    subprocess.run(['g++', '-std=c++17', '-I', tmp, Path(__file__).with_name('test-umnetx-window.cpp'),
                    '-o', window_test], check=True)
    subprocess.run([window_test], check=True)
    print('umnetx flushed queued bytes on window update and preserved zero window on FIN')
    # Route test DNS to an ephemeral unprivileged loopback resolver only.
    resolver.bind(('127.0.0.1', 0))
    target = 'to.sin_port = htons(flow.dport);'
    code = source.read_text()
    assert code.count(target) == 1
    source.write_text(code.replace(target, target + f"""
        if (dns) {{
            to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            to.sin_port = htons({resolver.getsockname()[1]});
        }}"""))
    subprocess.run(['g++', '-std=c++17', '-O2', source, '-o', binary], check=True)
    for port, route in [(6000, 'UMNETX_X11_PATH'), (4050, 'UMNETX_VIRGL_PATH'), (4051, 'UMNETX_WAYLAND_PATH'), (4052, 'UMNETX_MEDIA_PATH'), (4053, 'UMNETX_WAKE_PATH'), (4054, 'UMNETX_SHELL_PATH')]:
        path = str(Path(tmp) / f'bess{port}')
        display = str(Path(tmp) / f'socket{port}')
        with socket.socket(socket.AF_UNIX) as listener:
            listener.bind(display)
            listener.settimeout(3)
            listener.listen(1)
            env = {k: v for k, v in os.environ.items() if not k.startswith('UMNETX_')}
            env.update({route: display, 'UMNETX_LOG_PATH': os.devnull})
            status = Path(tmp) / 'ports'
            args = [binary, '--listen', path]
            forward = None
            with socket.socket() as busy:
                if port == 6000:
                    busy.bind(('127.0.0.1', 0))
                    busy.listen()
                    with socket.socket() as free:
                        free.bind(('127.0.0.1', 0))
                        forward = free.getsockname()[1]
                    args += ['--forward-bind', '127.0.0.1', '--forward',
                             f'{busy.getsockname()[1]}:10.0.2.15:80,{forward}:10.0.2.15:32000']
                    env['UMNETX_PORT_STATUS'] = str(status)
                with subprocess.Popen(args, cwd=tmp, env=env) as helper:
                    try:
                        exercise(helper, listener, path, port, resolver, forward, status)
                    finally:
                        helper.terminate()
