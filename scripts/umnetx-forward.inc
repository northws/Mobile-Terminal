// Android loopback -> guest. Only the relay thread accesses these sockets.
// Each flow retains at most two windows: unacknowledged BESS data and the
// guest bytes accepted on behalf of a slow Android reader.
static constexpr size_t FWD_WINDOW = 65535;
static constexpr size_t FWD_MSS = MTU - IP_HLEN_MIN - TCP_HLEN_MIN;

static void setup_forwards()
{
    const char *path = getenv("UMNETX_PORT_STATUS");
    FILE *report = path ? fopen(path, "w") : nullptr;
    for (Forward &f : g_fwd) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(g_fwd_bind);
        addr.sin_port = htons(f.host_port);
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        if (bind(fd, (sockaddr *)&addr, sizeof(addr)) || listen(fd, 16)) {
            close(fd); // A conflict must not take down UML or the other listeners.
            continue;
        }
        f.listen_fd = fd;
        if (report) fprintf(report, "%u\n", f.host_port);
    }
    if (report) fclose(report);
}

static void forward_packet(const FwdConn &c, uint32_t seq, uint8_t flags,
                           const uint8_t *data = nullptr, size_t size = 0)
{
    tcp_send_segment(g_guest_mac, g_gw_ip, c.guest_ip, c.sport, c.guest_port,
                     seq, c.ack, flags, (uint16_t)(FWD_WINDOW - c.pending.size()), data, size);
}

static void forward_close(FwdConn &c, bool reset = false)
{
    if (reset && c.established) forward_packet(c, c.seq_ours, TCP_RST | TCP_ACK);
    close(c.host_fd);
    c.host_fd = -1;
}

static void forward_accept(Forward &f)
{
    int fd = accept4(f.listen_fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) return;
    if (g_fwdconn.size() >= 64) {
        close(fd);
        return;
    }
    FwdConn c;
    c.host_fd = fd;
    c.guest_ip = f.guest_ip;
    c.guest_port = f.guest_port;
    static uint16_t next = 49152;
    do {
        c.sport = next++;
        if (!next) next = 49152;
    } while (std::any_of(g_fwdconn.begin(), g_fwdconn.end(),
                         [&](const FwdConn &other) { return other.sport == c.sport; }));
    c.send_una = (uint32_t)rand();
    c.seq_ours = c.send_una + 1;
    c.last = c.retry = relay_now();
    forward_packet(c, c.send_una, TCP_SYN);
    g_fwdconn.push_back(c);
}

static short forward_events(const FwdConn &c)
{
    if (!c.established) return 0;
    short events = c.pending.empty() ? 0 : POLLOUT;
    if (!c.host_eof && c.to_guest.size() < c.send_wnd) events |= POLLIN;
    return events;
}

static void forward_service(FwdConn &c, short events)
{
    if (c.host_fd < 0) return;
    const int64_t now = relay_now();
    const bool unacked = c.seq_ours != c.send_una;
    if ((events & (POLLERR | POLLNVAL)) || (!c.established && now - c.last >= 10000) ||
        ((unacked || c.guest_fin || c.host_eof) && now - c.last >= 120000)) {
        forward_close(c, true);
        return;
    }
    // The nonblocking BESS channel can drop a frame when the guest is busy.
    // Retry the oldest missing segment, including SYN and FIN, until ACKed.
    if (unacked && now - c.retry >= 1000) {
        if (!c.established) forward_packet(c, c.send_una, TCP_SYN);
        else if (!c.to_guest.empty()) forward_packet(c, c.send_una, TCP_ACK | TCP_PSH,
                c.to_guest.data(), std::min(c.to_guest.size(), FWD_MSS));
        else forward_packet(c, c.send_una, TCP_ACK | TCP_FIN);
        c.retry = now;
    }
    if (!c.established) return;
    if (!unacked && !c.host_eof && !c.send_wnd && now - c.retry >= 1000) {
        // Recover if the guest's window update was dropped on BESS.
        forward_packet(c, c.seq_ours - 1, TCP_ACK);
        c.retry = now;
    }
    if (!c.pending.empty() && (events & (POLLOUT | POLLHUP))) {
        ssize_t n = send(c.host_fd, c.pending.data(), c.pending.size(), MSG_NOSIGNAL);
        if (n > 0) {
            c.pending.erase(c.pending.begin(), c.pending.begin() + n);
            c.last = now;
            if (!c.guest_fin) forward_packet(c, c.seq_ours, TCP_ACK); // reopen the window
        } else if (errno != EAGAIN && errno != EINTR) {
            forward_close(c, true);
            return;
        }
    }
    if (c.guest_fin && c.pending.empty() && !c.write_closed) {
        shutdown(c.host_fd, SHUT_WR);
        c.write_closed = true;
    }
    if ((events & (POLLIN | POLLHUP)) && (forward_events(c) & POLLIN)) {
        uint8_t buf[16384];
        ssize_t n = recv(c.host_fd, buf, std::min(sizeof(buf), c.send_wnd - c.to_guest.size()), 0);
        if (!unacked) c.retry = now;
        if (n > 0) {
            c.last = now;
            c.to_guest.insert(c.to_guest.end(), buf, buf + n);
            for (size_t pos = 0; pos < (size_t)n; ) {
                size_t len = std::min(FWD_MSS, (size_t)n - pos);
                forward_packet(c, c.seq_ours, TCP_ACK | TCP_PSH, buf + pos, len);
                c.seq_ours += len;
                pos += len;
            }
        } else if (n == 0) {
            c.host_eof = true;
            c.last = now;
            forward_packet(c, c.seq_ours, TCP_ACK | TCP_FIN);
            ++c.seq_ours;
        } else if (errno != EAGAIN && errno != EINTR) {
            forward_close(c, true);
            return;
        }
    }
    if (c.host_eof && c.write_closed && c.seq_ours == c.send_una) forward_close(c);
}

// handle_tcp has already validated the header length.
static bool forward_handle_tcp(const uint8_t *tcp, size_t length, uint32_t src_ip, uint32_t dst_ip)
{
    if (dst_ip != g_gw_ip) return false;
    for (FwdConn &c : g_fwdconn) {
        if (c.host_fd < 0 || src_ip != c.guest_ip || rd16(tcp) != c.guest_port ||
            rd16(tcp + 2) != c.sport) continue;
        const uint8_t flags = tcp[13];
        if (flags & TCP_RST) {
            forward_close(c);
            return true;
        }
        const uint32_t seq = rd32(tcp + 4), ack = rd32(tcp + 8);
        const uint32_t advance = ack - c.send_una;
        if (!(flags & TCP_ACK) || advance > c.seq_ours - c.send_una) return true;
        if (!c.established) {
            if (!(flags & TCP_SYN) || ack != c.seq_ours) return true;
            c.ack = seq + 1;
            c.established = true;
        }
        if (advance) {
            c.send_una = ack;
            c.to_guest.erase(c.to_guest.begin(), c.to_guest.begin() + std::min<size_t>(advance, c.to_guest.size()));
            c.last = c.retry = relay_now();
        }
        c.send_wnd = rd16(tcp + 14);
        const size_t header = (tcp[12] >> 4) * 4;
        const size_t size = length - header;
        if (!c.guest_fin && seq == c.ack && size <= FWD_WINDOW - c.pending.size()) {
            if (size) {
                c.pending.insert(c.pending.end(), tcp + header, tcp + length);
                c.ack += size;
                c.last = relay_now();
            }
            if (flags & TCP_FIN) {
                ++c.ack;
                c.guest_fin = true;
                c.last = relay_now();
            }
        }
        if (size || (flags & (TCP_SYN | TCP_FIN))) forward_packet(c, c.seq_ours, TCP_ACK);
        return true;
    }
    return false;
}
