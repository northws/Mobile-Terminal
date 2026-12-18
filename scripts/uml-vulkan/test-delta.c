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
static void reject(uint32_t size) {
    deliver();
    if (!setjmp(jump)) {
        get_delta(guest, guest_last, size);
        abort();
    }
}
int main(void) {
    uint32_t n = UML_MAP_CHUNK;
    assert(!put_delta(guest, guest_last, n));
    guest[0] = 1;
    guest[n-1] = 2;
    host[3] = 3;
    assert(put_delta(guest, guest_last, n));
    assert(outgoing.len == 2 * (UML_MAP_PAGE+8));
    deliver();
    get_delta(host, host_last, n);
    check_end();
    assert(host[0] == 1 && host[3] == 3 && host[n-1] == 2);
    assert(put_delta(host, host_last, n));
    deliver();
    get_delta(guest, guest_last, n);
    assert(guest[3] == 3 && !memcmp(guest, host, n));
    memset(guest, 0x5a, n);
    assert(put_delta(guest, guest_last, n));
    deliver();
    get_delta(host, host_last, n);
    assert(!memcmp(guest, host, n) && !put_delta(host, host_last, n));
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
