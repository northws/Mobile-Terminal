// Keep DNS and UDP off the critical path of Wayland, VirGL and TCP. Only the
// relay thread owns sockets, packet buffers and guest frame sequence numbers.
struct UdpFlow {
    Mac mac;
    uint32_t src, dst;
    uint16_t sport, dport;
    int fd = -1;
    int resolver = 0;
    int64_t deadline = 0;
    std::vector<uint8_t> query; // Only retained while waiting for DNS.
};
static std::vector<UdpFlow> udp_flows;

static int64_t relay_now()
{
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return int64_t(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

static bool udp_start(UdpFlow &flow, const uint8_t *data, size_t size)
{
    const bool dns = !flow.query.empty();
    do {
        if (dns && flow.resolver >= g_upstream_count) return false;
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = dns ? g_upstream_dns[flow.resolver++] : htonl(flow.dst);
        to.sin_port = htons(flow.dport);
        int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd < 0) return false;
        if (connect(fd, (sockaddr *)&to, sizeof(to)) == 0 &&
            send(fd, data, size, 0) == (ssize_t)size) {
            flow.fd = fd;
            flow.deadline = relay_now() + (dns ? 3000 : 30000);
            return true;
        }
        close(fd);
    } while (dns);
    return false;
}

static void handle_udp(const uint8_t *ip, size_t iplen, const Mac &mac)
{
    if (iplen < IP_HLEN_MIN + UDP_HLEN) return;
    const uint8_t *udp = ip + IP_HLEN_MIN;
    uint16_t len = rd16(udp + 4);
    if (len < UDP_HLEN || len > iplen - IP_HLEN_MIN || len > MTU - IP_HLEN_MIN) return;
    UdpFlow flow{};
    flow.mac = mac;
    flow.src = rd32(ip + 12);
    flow.dst = rd32(ip + 16);
    flow.sport = rd16(udp);
    flow.dport = rd16(udp + 2);
    const uint8_t *data = udp + UDP_HLEN;
    size_t size = len - UDP_HLEN;
    if (flow.dst == g_dns_ip) {
        if (flow.dport != 53 || size < 12) return;
        flow.query.assign(data, data + size);
    } else {
        // Reuse a connected socket for the entire four-tuple (e.g. QUIC).
        for (auto &old : udp_flows) {
            if (old.src == flow.src && old.dst == flow.dst &&
                old.sport == flow.sport && old.dport == flow.dport) {
                if (send(old.fd, data, size, 0) == (ssize_t)size)
                    old.deadline = relay_now() + 30000;
                return;
            }
        }
    }
    if (udp_flows.size() >= 128) return;
    if (udp_start(flow, data, size)) udp_flows.push_back(std::move(flow));
}

static void udp_reply(const Mac &src_mac, uint32_t src_ip, uint32_t dst_ip,
                      uint16_t sport, uint16_t dport, uint8_t *rbuf, size_t rlen)
{
    // UMNETX_UDP_CHECKSUM
}

static void udp_poll(const std::vector<pollfd> &pfds, size_t base)
{
    const int64_t now = relay_now();
    // Run before accepting guest packets, in reverse order so erasure cannot
    // change the correspondence between descriptors and flows still to visit.
    for (size_t i = udp_flows.size(); i-- > 0;) {
        auto &flow = udp_flows[i];
        bool dns = !flow.query.empty();
        bool retry = true;
        if (pfds[base + i].revents) {
            uint8_t buf[MTU - IP_HLEN_MIN - UDP_HLEN];
            ssize_t n = recv(flow.fd, buf, sizeof(buf), MSG_TRUNC | MSG_DONTWAIT);
            if (n >= 0 && (size_t)n <= sizeof(buf) &&
                (!dns || (n >= 12 && rd16(buf) == rd16(flow.query.data()) && (buf[2] & 0x80)))) {
                if (dns) n = dns_strip_aaaa(buf, (size_t)n);
                if (n >= 0) udp_reply(flow.mac, flow.src, flow.dst, flow.sport, flow.dport, buf, n);
                if (!dns) {
                    flow.deadline = now + 30000;
                    continue;
                }
                retry = false;
            } else if (now < flow.deadline && (n >= 0 || errno == EAGAIN || errno == EINTR)) {
                continue;
            }
        } else if (now < flow.deadline) continue;
        close(flow.fd);
        if (dns && retry && udp_start(flow, flow.query.data(), flow.query.size())) continue;
        udp_flows.erase(udp_flows.begin() + i);
    }
}
