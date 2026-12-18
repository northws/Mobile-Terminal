/* Run independently of Vulkan hardware. Exercise the wire reader on chunk
 * boundaries and merge simultaneous writes to disjoint bytes of one page. */
#include "wire.h"
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
static jmp_buf jump;
static _Noreturn void fail(void) { longjmp(jump, 1); }
static uint8_t host[UML_MAP_CHUNK], guest[UML_MAP_CHUNK];
static uint8_t host_last[UML_MAP_CHUNK], guest_last[UML_MAP_CHUNK];
static void deliver(void) {
    incoming.pos = 0;
    incoming.len = outgoing.len;
    memcpy(incoming.data, outgoing.data, incoming.len);
    outgoing.len = 0;
}
static void reject_changes(uint32_t size, bool compact) {
    deliver();
    if (!setjmp(jump)) {
        get_changes(guest, guest_last, size, compact);
        abort();
    }
}
static void reject(uint32_t size) { reject_changes(size, false); }
static void spans(void) {
    const uint32_t size = UML_MAP_CHUNK - 13;
    guest[3000] = 9;
    guest[size-1] = 7;
    host[3001] = 3;
    assert(put_changes(guest, guest_last, size, true));
    assert(outgoing.len == 8+64+8+51);
    deliver();
    get_changes(host, host_last, size, true);
    assert(host[3000]==9 && host[3001]==3 && host[size-1]==7);
    assert(put_changes(host, host_last, size, true));
    deliver();
    get_changes(guest, guest_last, size, true);
    assert(!memcmp(host, guest, size));
    struct map_span invalid[] = {{0,0},{1,64},{0,63},{4096-64,128},{size,1},{0,UINT32_MAX}};
    for (unsigned i=0; i<sizeof(invalid)/sizeof(*invalid); ++i) {
        push(invalid+i, sizeof(*invalid)); push(guest, 128); reject_changes(size, true);
    }
    for (unsigned i=0; i<2; ++i) {
        push(&(struct map_span){i*64,64}, 8); push(guest, 64);
    }
    reject_changes(size, true);
    push(&(struct map_span){0,64}, 8); push(guest, 63); reject_changes(size, true);
    memset(guest, 0, sizeof(guest)); memset(host, 0, sizeof(host));
    memset(guest_last, 0, sizeof(guest_last)); memset(host_last, 0, sizeof(host_last));
}
static void workloads(void) {
    const uint32_t n=UML_MAP_CHUNK, pages=n/UML_MAP_PAGE;
    for (int compact=0;compact<=1;compact++) for (int pattern=0;pattern<3;pattern++) {
        struct map_profile stats={0};
        memset(guest,0,n); memset(host,0,n); memset(guest_last,0,n); memset(host_last,0,n);
        for (uint32_t i=0;i<n;i+=UML_MAP_PAGE) {
            if (pattern==0) guest[i+1234]=1;
            else if (pattern==1) guest[i]=guest[i+UML_MAP_PAGE-1]=1;
            else memset(guest+i,1,UML_MAP_PAGE);
        }
        assert(put_profiled(guest,guest_last,n,compact,&stats));
        assert(stats.pages==pages && stats.changed==(pattern==2?n:pages*(pattern+1)));
        assert(stats.gaps==((pattern==1 || (!compact && !pattern))?pages:0));
        assert(outgoing.len==pages*(8+((compact && !pattern)?64:UML_MAP_PAGE)));
        deliver(); get_changes(host,host_last,n,compact); check_end();
        assert(!memcmp(host,guest,n) && !memcmp(host_last,guest_last,n));
    }
    memset(guest,0,n); memset(host,0,n); memset(guest_last,0,n); memset(host_last,0,n);
}
int main(void) {
    workloads();
    spans();
    uint32_t n = UML_MAP_CHUNK;
    assert(!put_changes(guest, guest_last, n, false));
    guest[0] = 1;
    guest[n-1] = 2;
    host[3] = 3;
    assert(put_changes(guest, guest_last, n, false));
    assert(outgoing.len == 2 * (UML_MAP_PAGE+8));
    deliver();
    get_changes(host, host_last, n, false);
    check_end();
    assert(host[0] == 1 && host[3] == 3 && host[n-1] == 2);
    assert(put_changes(host, host_last, n, false));
    deliver();
    get_changes(guest, guest_last, n, false);
    assert(guest[3] == 3 && !memcmp(guest, host, n));
    memset(guest, 0x5a, n);
    assert(put_changes(guest, guest_last, n, false));
    deliver();
    get_changes(host, host_last, n, false);
    assert(!memcmp(guest, host, n) && !put_changes(host, host_last, n, false));
    for (int val=0; val<=2; val+=2) {
        const unsigned off = UML_MAP_PAGE-128, bytes = UML_MAP_PAGE+256;
        memset(host, 1, n);
        memset(host_last, 0, n);
        memset(guest+off, val, bytes);
        push(guest+off, bytes);
        deliver();
        get_range(host+off, host_last+off, bytes);
        assert(!memcmp(host+off, guest+off, bytes));
        assert(!memcmp(host_last+off, guest+off, bytes));
        assert(host[off-1]==1 && host[off+bytes]==1 && !host_last[off-1]);
    }
    push(guest, 3); deliver();
    if (!setjmp(jump)) { get_range(host, host_last, 4); abort(); }
    if (!setjmp(jump)) { get_range(host, host_last, 0); abort(); }
    uint32_t pos = 0;
    push(&pos, 4); push(guest, 15); reject(16);
    pos = 1;
    push(&pos, 4); push(guest, 15); reject(16);
    pos = UML_MAP_PAGE;
    push(&pos, 4); reject(UML_MAP_PAGE);
    pos = 0;
    for (int i=0; i<2; ++i) { push(&pos, 4); push(guest, 15); }
    reject(15);
    reject(0);
    reject(n+1);
    puts("Vulkan mapping delta round trip and invalid page tests passed.");
    return 0;
}
