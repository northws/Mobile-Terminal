#!/usr/bin/env python3
"""Adapt the pinned umnetx relay for Android, Wayland, Xwayland and idle connections."""

from pathlib import Path
import sys
import subprocess


source_path = Path(sys.argv[1])
source = source_path.read_text(encoding="utf-8")
if 'class RelayQueue {' in source:
    sys.exit(0)
replacements = (
    # Use larger segments only on the private VirGL, Wayland and video sockets.
    # Match the BESS receive MTU in UmlEnvironment. Leave UDP, Docker and
    # all other TCP flows at 1500 and keep their advertised MSS unchanged.
    (
        'static const int MAX_FRAME = 14 + 1500;',
        'static const int BRIDGE_MTU = 7600;\n'
        'static const int MAX_FRAME = 14 + BRIDGE_MTU;',
    ),
    (
        '    size_t chunk_limit = (size_t)MAX_FRAME - ETH_HLEN - IP_HLEN_MIN - TCP_HLEN_MIN;',
        '    const bool bridge = c.h_ip == g_gw_ip && c.h_port >= 4050 && c.h_port <= 4053;\n'
        '    size_t chunk_limit = (bridge ? BRIDGE_MTU : MTU) - IP_HLEN_MIN - TCP_HLEN_MIN;',
    ),
    # A SYN without an MSS option makes Linux use 536-byte IPv4 segments.
    # Match the MTU of vec0, particularly for Chromium texture transfers.
    (
        '    size_t tcplen = TCP_HLEN_MIN + datalen;',
        '    size_t header = TCP_HLEN_MIN + ((flags & TCP_SYN) ? 4 : 0);\n'
        '    size_t tcplen = header + datalen;',
    ),
    (
        '    t[12] = (uint8_t)((TCP_HLEN_MIN / 4) << 4);',
        '    t[12] = (uint8_t)((header / 4) << 4);\n'
        '    if (flags & TCP_SYN) {\n'
        '        t[20] = 2; t[21] = 4;\n'
        '        const bool bridge = src_ip == g_gw_ip && sport >= 4050 && sport <= 4053;\n'
        '        wr16(t + 22, (bridge ? BRIDGE_MTU : MTU) - IP_HLEN_MIN - TCP_HLEN_MIN);\n'
        '    }',
    ),
    (
        '        memcpy(t + TCP_HLEN_MIN, data, datalen);',
        '        memcpy(t + header, data, datalen);',
    ),
    # EOF is permanently readable and POLLHUP fires even with events=0. Leave
    # these sockets out of poll until the guest drains the queue or closes.
    (
        '            if (kv.second.fd < 0)\n                continue;\n            struct pollfd pfd = {',
        '            if (kv.second.fd < 0 || kv.second.host_eof ||\n'
        '                kv.second.pending.size() >= 512 * 1024)\n'
        '                continue;\n            struct pollfd pfd = {',
    ),
    (
        '            if (hc.fd >= 0 && hc.syn_sent && hc.pending.size() < 512 * 1024)\n'
        '                tcp_relay_activity(hc);\n\n            hc.last = time(nullptr);',
        '            if (hc.fd >= 0 && hc.syn_sent && !hc.host_eof && hc.pending.size() < 512 * 1024)\n'
        '                tcp_relay_activity(hc);\n\n'
        '            // Age out half-closed flows while retaining idle X11 sessions.\n'
        '            if (!hc.host_eof) hc.last = time(nullptr);',
    ),
    (
        '        c.fd = socket(AF_INET, SOCK_STREAM, 0);',
        """        // Route only these virtual gateway ports to private Unix sockets.
        const bool x11 = dst_ip == g_gw_ip && dport == 6000;
        const bool virgl = dst_ip == g_gw_ip && dport == 4050;
        const bool wayland = dst_ip == g_gw_ip && dport == 4051;
        const bool media = dst_ip == g_gw_ip && dport == 4052;
        const bool wake = dst_ip == g_gw_ip && dport == 4053;
        const bool shell = dst_ip == g_gw_ip && dport == 4054;
        const bool local = x11 || virgl || wayland || media || wake || shell;
        struct sockaddr_un display = {};
        if (local) {
            const char *path = getenv(shell ? "UMNETX_SHELL_PATH" :
                                      wake ? "UMNETX_WAKE_PATH" :
                                      media ? "UMNETX_MEDIA_PATH" :
                                      wayland ? "UMNETX_WAYLAND_PATH" :
                                      virgl ? "UMNETX_VIRGL_PATH" : "UMNETX_X11_PATH");
            if (!path || !*path || strlen(path) >= sizeof(display.sun_path)) {
                tcp_reset(src_mac, dst_ip, src_ip, dport, sport, 0, seq + 1, true);
                return;
            }
            display.sun_family = AF_UNIX;
            memcpy(display.sun_path, path, strlen(path) + 1);
        }
        c.fd = socket(local ? AF_UNIX : AF_INET, SOCK_STREAM, 0);""",
    ),
    (
        '        int r = connect(c.fd, (struct sockaddr *)&sa, sizeof(sa));',
        """        int r = local ? connect(c.fd, (struct sockaddr *)&display, sizeof(display))
                    : connect(c.fd, (struct sockaddr *)&sa, sizeof(sa));""",
    ),
    (
        'static void trace(const char *msg)\n'
        '{\n'
        '    FILE *f = fopen("/tmp/umnetx.trace", "a");\n'
        '    if (f) { fprintf(f, "%s\\n", msg); fclose(f); }\n'
        '}',
        'static void trace(const char *msg)\n'
        '{\n'
        '    (void)msg;\n'
        '}',
    ),
    (
        '    strncat(path, "umnetx.log", sizeof(path) - strlen(path) - 1);',
        '    const char *configured_log = getenv("UMNETX_LOG_PATH");\n'
        '    if (configured_log && *configured_log) {\n'
        '        int written = snprintf(path, sizeof(path), "%s", configured_log);\n'
        '        if (written < 0 || (size_t)written >= sizeof(path))\n'
        '            return;\n'
        '    } else {\n'
        '        strncat(path, "umnetx.log", sizeof(path) - strlen(path) - 1);\n'
        '    }',
    ),
)

for old, new in replacements:
    if old in source:
        source = source.replace(old, new, 1)
    elif new not in source:
        raise SystemExit(f"expected umnetx source block is missing from {source_path}")


# Preserve the pinned upstream IPv4 and UDP checksum implementation.
if 'struct UdpFlow {' not in source:
    begin = source.index('/* Send one query to one server.')
    checksum = source.index('    /* Rebuild the datagram', begin)
    end = source.index('\n}', checksum)
    udp = Path(__file__).with_name('umnetx-udp.inc').read_text(encoding='utf-8')
    source = source[:begin] + udp.replace('    // UMNETX_UDP_CHECKSUM', source[checksum:end]) + source[end + 2:]
    poll = '        int r = poll(pfds.data(), (nfds_t)pfds.size(), 200);'
    service = '        /* ---- guest frames ---- */'
    if source.count(poll) != 1 or source.count(service) != 1:
        raise SystemExit('unexpected umnetx poll loop')
    source = source.replace(poll, '''        size_t udp_base = pfds.size();
        for (const auto &flow : udp_flows)
            pfds.push_back({flow.fd, POLLIN, 0});
''' + poll).replace(service, '        udp_poll(pfds, udp_base);\n' + service)

# Keep the upstream CLI and frame encoder. Replace the unfinished inbound
# relay and snapshot poll slots before accepting additional connections.
if 'static short forward_events(' not in source:
    source = source.replace('#include <arpa/inet.h>', '#include <algorithm>\n#include <arpa/inet.h>')
    begin = source.index('    bool syn_sent = false;', source.index('struct FwdConn {'))
    end = source.index('    bool established = false;', begin)
    source = source[:begin] + """    bool host_eof = false, guest_fin = false, write_closed = false;
    time_t retry = 0;
""" + source[end:]
    begin = source.index('/*\n * Set up the listening sockets described by --forward.')
    end = source.index('static void handle_tcp(', begin)
    forward = Path(__file__).with_name('umnetx-forward.inc').read_text(encoding='utf-8')
    source = source[:begin] + forward + '\n' + source[end:]
    begin = source.index('    /* Bring up any --forward listeners')
    end = source.index('    g_chan = accept_uml(', begin)
    source = source[:begin] + source[end:]
    listen = '    int listen_fd = listen_on(listen_path);'
    if source.count(listen) != 1:
        raise SystemExit('unexpected umnetx listener setup')
    source = source.replace(listen, '    if (!g_fwd.empty()) setup_forwards();\n' + listen)
    begin = source.index('        for (FwdConn &fc : g_fwdconn)')
    end = source.index('        size_t udp_base', begin)
    source = source[:begin] + """        size_t polled_forwards = g_fwdconn.size();
        for (const FwdConn &fc : g_fwdconn) {
            short events = forward_events(fc);
            pfds.push_back({events ? fc.host_fd : -1, events, 0});
        }

""" + source[end:]
    begin = source.index('            size_t ci = fwd_conn_base;')
    end = source.index('            /* Reap finished forwarded flows.', begin)
    source = source[:begin] + """            for (size_t i = 0; i < polled_forwards; ++i)
                forward_service(g_fwdconn[i], pfds[fwd_conn_base + i].revents);

""" + source[end:]

source_path.write_text(source, encoding='utf-8', newline='')
patch = Path(__file__).resolve().parents[1] / 'upstream' / 'umnetx-perf.patch'
subprocess.run(['patch', '--batch', '--fuzz=0', '--no-backup-if-mismatch', str(source_path), str(patch)], check=True)
