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


def guest_packet(port, flags, acknowledgement=0):
    # The BESS socket carries Ethernet packets. Display services use private gateway routes.
    ethernet = bytes.fromhex('020000000002 020000000001 0800')
    ip = struct.pack('!BBHHHBBH4s4s', 0x45, 0, 40, 1, 0, 64, 6, 0,
                     socket.inet_aton('10.0.2.15'), socket.inet_aton('10.0.2.2'))
    tcp = struct.pack('!HHIIBBHHH', 32000, port, 1 if flags == 2 else 2,
                      acknowledgement, 0x50, flags, 65535, 0, 0)
    return ethernet + ip + tcp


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


def cpu_seconds(process):
    fields = Path(f'/proc/{process.pid}/stat').read_text().split()
    return (int(fields[13]) + int(fields[14])) / os.sysconf('SC_CLK_TCK')


def exercise(process, listener, path, port, resolver):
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
        if port == 4050:
            check_dns(guest, resolver)
            check_udp_fairness(guest, port)
        disabled = 6000 if port == 4051 else 4051
        guest.sendall(guest_packet(disabled, 2))
        reset = guest.recv(2048)
        assert reset[47] & 4 and struct.unpack_from('!H', reset, 34)[0] == disabled, 'missing private route must reset'
        guest.sendall(guest_packet(port, 2))
        peer, _ = listener.accept()
        with peer:
            synack = guest.recv(2048)
            assert synack[47] & 0x12 == 0x12
            mss = 7560 if port in (4050, 4051, 4052, 4053) else 1460
            assert synack[46] >> 4 == 6 and synack[54:58] == struct.pack('!BBH', 2, 4, mss)
            ack = (struct.unpack_from('!I', synack, 38)[0] + 1) & 0xffffffff
            guest.sendall(guest_packet(port, 16, ack))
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
    for port, route in [(6000, 'UMNETX_X11_PATH'), (4050, 'UMNETX_VIRGL_PATH'), (4051, 'UMNETX_WAYLAND_PATH'), (4052, 'UMNETX_MEDIA_PATH'), (4053, 'UMNETX_WAKE_PATH')]:
        path = str(Path(tmp) / f'bess{port}')
        display = str(Path(tmp) / f'socket{port}')
        with socket.socket(socket.AF_UNIX) as listener:
            listener.bind(display)
            listener.settimeout(3)
            listener.listen(1)
            env = {k: v for k, v in os.environ.items() if not k.startswith('UMNETX_')}
            env.update({route: display, 'UMNETX_LOG_PATH': os.devnull})
            with subprocess.Popen([binary, '--listen', path], cwd=tmp, env=env) as helper:
                try:
                    exercise(helper, listener, path, port, resolver)
                finally:
                    helper.terminate()
