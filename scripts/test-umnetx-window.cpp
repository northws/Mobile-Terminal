#include <cassert>
#define main relay_main
#include "umnetx.cpp"
#undef main

int main()
{
    int channel[2];
    assert(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, channel) == 0);
    g_chan = channel[0];
    g_fwdconn.emplace_back();
    auto &forward = g_fwdconn.back();
    forward.host_fd = channel[0];
    forward.established = true;
    forward.guest_ip = 1;
    forward.guest_port = 32000;
    forward.sport = 49152;
    forward.send_wnd = 0;
    const uint8_t payload[] = {7, 8, 9};
    forward.to_guest.append(payload, payload + sizeof(payload));
    uint8_t ack[20] = {};
    wr16(ack, forward.guest_port);
    wr16(ack + 2, forward.sport);
    ack[12] = 5 << 4;
    ack[13] = TCP_ACK;
    wr16(ack + 14, sizeof(payload));
    blocked_frames.emplace_back();
    assert(forward_handle_tcp(ack, sizeof(ack), 1, g_gw_ip));
    assert(forward.seq_ours == 0);
    blocked_frames.clear();
    assert(forward_handle_tcp(ack, sizeof(ack), 1, g_gw_ip));
    uint8_t packet[128];
    assert(recv(channel[1], packet, sizeof(packet), MSG_DONTWAIT) == 57);
    assert(!memcmp(packet + 54, payload, sizeof(payload)));
    assert(forward_handle_tcp(ack, sizeof(ack), 1, g_gw_ip));
    assert(recv(channel[1], packet, sizeof(packet), MSG_DONTWAIT) < 0 && errno == EAGAIN);

    TcpConn connection{};
    connection.syn_sent = true;
    connection.host_eof = true;
    std::vector<uint8_t> full(512 * 1024);
    connection.to_host.append(full.data(), full.data() + full.size());
    tcp_flush_to_guest(connection);
    assert(recv(channel[1], packet, sizeof(packet), MSG_DONTWAIT) == 54);
    assert(packet[47] == (TCP_FIN | TCP_ACK) && rd16(packet + 48) == 0);
    close(channel[1]);
    assert(!write_frame(payload, sizeof(payload)) && channel_failed);
    close(channel[0]);
}
