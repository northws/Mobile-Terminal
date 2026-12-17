/* Debian guest H.264 bridge. Big-endian UMV1 request/reply, one access unit
 * in, zero or more packets out. A zero length input queues EOS and drains. */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define LIMIT (4u << 20)
#define TEST_FRAMES 12u
static unsigned char data[LIMIT], reply[LIMIT];
static int fd;
static size_t pixels;
static unsigned frames;
static int testing, playing;
static FILE *sink;
static void die(const char *why) {
    fprintf(stderr, "uml-media: %s\n", why);
    exit(1);
}
static void transfer(void *p, size_t bytes, int send_data) {
    unsigned char *b = p;
    while (bytes) {
        ssize_t n = send_data ? send(fd,b,bytes,MSG_NOSIGNAL) : recv(fd,b,bytes,0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) die("codec unavailable, timed out or rejected input");
        b += n;
        bytes -= n;
    }
}
static unsigned length(void) {
    uint32_t n;
    transfer(&n,4,0);
    return ntohl(n);
}
static void open_codec(int mode, unsigned w, unsigned h, unsigned fps, unsigned rate) {
    struct sockaddr_in addr = {.sin_family=AF_INET, .sin_port=htons(4052)};
    inet_pton(AF_INET,"10.0.2.2",&addr.sin_addr);
    fd = socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
    struct timeval t = {.tv_sec=20};
    int one=1;
    if (fd < 0 || setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one)) || setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof(t)) ||
        setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof(t)) || connect(fd,(void *)&addr,sizeof(addr)))
        die("start VirGL from the Android dock before using MediaCodec");
    uint32_t header[] = {htonl(0x554d5631),htonl(mode),htonl(w),htonl(h),htonl(fps),htonl(rate)};
    transfer(header,sizeof(header),1);
    unsigned n = length();
    char name[256];
    if (!n || n >= sizeof(name)) die("invalid codec name");
    transfer(name,n,0);
    name[n] = 0;
    fprintf(stderr,"MediaCodec %s %s %ux%u\n", mode == 1 ? "encode" : playing ? "play" : "decode", name,w,h);
}
static unsigned sample(unsigned index, size_t pos) {
    if (pos < pixels) return 40 + index*13 + (pos%320 >= 160 ? 26 : 0);
    return pos < pixels + pixels/4 ? 87 : 171;
}
static void packet(size_t size, int encode) {
    uint32_t n = htonl(size);
    struct iovec parts[] = {{&n,4},{data,size}};
    struct msghdr msg = {.msg_iov=parts,.msg_iovlen=2};
    ssize_t sent;
    do sent=sendmsg(fd,&msg,MSG_NOSIGNAL); while (sent<0 && errno==EINTR);
    if (sent<=0) die("codec unavailable");
    if (sent<4) transfer((unsigned char *)&n+sent,4-sent,1);
    size_t payload=sent>4 ? sent-4 : 0;
    transfer(data+payload,size-payload,1);
    for (;;) {
        unsigned len = length();
        if (!len) break;
        if (playing) {
            if (size || len != 8 || frames) die("invalid presentation report");
            frames = length();
            unsigned rendered = length();
            if (!rendered || rendered > frames) die("invalid rendered count");
            if (playing == 5 && getenv("UML_VIDEO_OUTPUT") && !strcmp(getenv("UML_VIDEO_OUTPUT"), "ahb")) {
                uint32_t counts[] = {htonl(frames), htonl(rendered)};
                if (fwrite(counts, sizeof(counts), 1, sink) != 1) die("report write failed");
            }
            if (playing == 5)
                fprintf(stderr,"AHB submitted=%u committed=%u pixel_bytes=0\n",frames,rendered);
            else fprintf(stderr,"Surface submitted=%u rendered=%u pixel_bytes=0\n",frames,rendered);
            continue;
        }
        if (len > LIMIT || (!encode && len != pixels*3/2)) die("bad output packet size");
        transfer(reply,len,0);
        if (!encode && testing) {
            unsigned long long sum = 0;
            for (unsigned i=0; i<len; i++) sum += abs((int)reply[i] - (int)sample(frames,i));
            fprintf(stderr,"frame %u mean error %.3f\n",frames,(double)sum/len);
            if (sum > 8ull*len) die("decoded pixel mismatch");
        } else if (fwrite(reply,1,len,sink) != len) die("write failed");
        if (!encode) ++frames;
    }
}
static void encode(FILE *input) {
    size_t bytes = pixels*3/2;
    for (unsigned i=0;;i++) {
        if (testing) {
            if (i == TEST_FRAMES) break;
            for (size_t x=0;x<bytes;x++) data[x]=sample(i,x);
        } else {
            size_t n = fread(data,1,bytes,input);
            if (n != bytes) {
                if (n || ferror(input)) die("incomplete I420 frame");
                if (!i) die("empty input");
                break;
            }
        }
        packet(bytes,1);
    }
    packet(0,1);
    if (fflush(sink)) die("output flush failed");
    close(fd);
}
/* Progressive Annex B. Group SPS/PPS and prefix SEI with the following
 * picture. first_mb_in_slice == 0 starts a new access unit (Exp-Golomb 1). */
static void decode(FILE *input) {
    size_t used=0, start=0, zeros=0;
    int have_picture=0, have_start=0;
    unsigned char chunk[32768];
    size_t count;
    while ((count=fread(chunk,1,sizeof(chunk),input))) for (size_t i=0;i<count;++i) {
        int ch=chunk[i];
        if (used == LIMIT) die("access unit exceeds 4 MiB");
        data[used++] = ch;
        if (ch == 1 && zeros >= 2) {
            start = used - (zeros >= 3 ? 4 : 3);
            have_start = 1;
        } else if (have_start && used >= start+5 &&
                   used == start + (data[start+2] == 1 ? 5 : 6)) {
            int type = data[used-2] & 31;
            int picture = type == 1 || type == 5;
            if (have_picture && ((picture && (ch & 128)) || (type >= 6 && type <= 9))) {
                packet(start,0);
                memmove(data,data+start,used-start);
                used -= start;
                have_picture = 0;
            }
            if (picture) have_picture=1;
            have_start=0;
        }
        zeros = ch == 0 ? zeros+1 : 0;
    }
    if (ferror(input) || !have_picture) die("expected progressive Annex B H.264");
    packet(used,0);
    packet(0,0);
    close(fd);
    if (!frames || (testing && frames != TEST_FRAMES)) die("wrong decoded frame count");
    if (!testing && fflush(sink)) die("output flush failed");
    fprintf(stderr,"Decoded %u frames\n",frames);
}
static unsigned number(const char *s, unsigned lo, unsigned hi) {
    char *end;
    unsigned long n = strtoul(s,&end,10);
    if (*end || n<lo || n>hi) die("invalid dimensions, frame rate or bit rate");
    return n;
}
int main(int argc, char **argv) {
    testing = argc == 2 && !strcmp(argv[1],"--check");
    int enc = argc == 6 && !strcmp(argv[1],"encode");
    int dec = argc == 5 && !strcmp(argv[1],"decode");
    if (argc == 5 && !strcmp(argv[1],"play")) playing = 3;
    if (argc == 5 && !strcmp(argv[1],"play-ahb")) playing = 5;
    if (!testing && !enc && !dec && !playing) die("use --check | encode W H FPS BPS < in.i420 > out.h264 | decode W H FPS < in.h264 > out.i420 | play W H FPS < in.h264 | play-ahb W H FPS < in.h264");
    unsigned w=testing?320:number(argv[2],64,1920), h=testing?240:number(argv[3],64,1080);
    unsigned fps=testing?30:number(argv[4],1,60), rate=enc?number(argv[5],64000,20000000):1000000;
    if ((w|h)&1) die("even dimensions required");
    pixels=(size_t)w*h;
    sink=testing?tmpfile():stdout;
    if (!sink) die("cannot open temporary stream");
    if (enc || testing) {
        open_codec(1,w,h,fps,rate);
        encode(stdin);
    }
    if (dec || playing || testing) {
        if (testing) rewind(sink);
        open_codec(playing ? playing : 2,w,h,fps,rate);
        decode(testing?sink:stdin);
    }
    if (testing) { fclose(sink); puts("MediaCodec AVC: 12 I420 frames verified."); }
    return 0;
}
