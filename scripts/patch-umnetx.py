#!/usr/bin/env python3
"""Adapt the pinned umnetx relay for Android, Wayland, Xwayland and idle connections."""

from pathlib import Path
import sys


source_path = Path(sys.argv[1])
source = source_path.read_text(encoding="utf-8")
replacements = (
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
        const bool local = x11 || virgl || wayland || media;
        struct sockaddr_un display = {};
        if (local) {
            const char *path = getenv(media ? "UMNETX_MEDIA_PATH" :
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

source_path.write_text(source, encoding="utf-8", newline="")
