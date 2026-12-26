#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned int spinlock_t;
#define ____cacheline_aligned_in_smp
#include "extracted-types.h"

#define PAGE_SIZE (1UL << PAGE_SHIFT)
#define PAGE_MASK (~(PAGE_SIZE - 1))
#define min(left, right) ((left) < (right) ? (left) : (right))
#define max(left, right) ((left) > (right) ? (left) : (right))
#define min_t(type, left, right) min((type)(left), (type)(right))
#define clamp(value, lower, upper) min(max(value, lower), upper)
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
#define scoped_guard(kind, lock) for (bool scoped = ((void)(lock), true); scoped; scoped = false)
#define guard(kind) (void)
#define WRITE_ONCE(target, value) ((target) = (value))
#define READ_ONCE(target) (target)
#define smp_store_release(target, value) (*(target) = (value))
#define smp_mb() ((void)0)
#define preempt_disable() ((void)0)
#define preempt_enable() ((void)0)
#define wake_up_var(target) ((void)(target))
#define pr_warn_ratelimited(...) abort()
#define uml_parallel_elapsed(event, elapsed) ((void)(elapsed))
#define UML_PARALLEL_MAP_SET_PTES 1
#define UML_PARALLEL_STOP_REUSE 2
#define UML_PARALLEL_STOP_ERROR 3
#define UML_PARALLEL_STOP_ACTIVE 4
#define TASK_PAGES 192
#define PTE_SLOTS 96
#define RANDOM_GROUPS 75000U
#define SEED UINT32_C(0xb34f187c)

typedef struct { unsigned long pte; } pte_t;
#define pte_val(entry) ((entry).pte)
#define __pte(value) ((pte_t){ .pte = (value) })

struct stub_pool { struct stub_ranges dirty; unsigned int count; struct um_grant *grants; };
struct mm_id { struct stub_pool *pool; };
struct mm_context {
    struct mm_id id;
    unsigned long sync_tlb_range_from, sync_tlb_range_to, stop_seq, stop_done;
    unsigned long prefault_next;
    unsigned int prefault_level;
    unsigned int revocations, sync_tlb_lock;
    bool workers_quiet, clear_holes, rebuild;
};
struct mm_struct { struct mm_context context; };
struct vm_ops { bool rebuild, clear_holes; };

static unsigned int parallel_tune, set_count, pte_width;
static unsigned int group_number, batch_number, mark_number;
static uint32_t random_state = SEED;

static void check(bool valid, const char *description)
{
    if (!valid) {
        fprintf(stderr, "FAIL page=%lu seed=%08x group=%u batch=%u mark=%u %s\n",
                PAGE_SIZE, SEED, group_number, batch_number, mark_number, description);
        exit(1);
    }
}

static unsigned long long uml_parallel_now(void) { return 0; }
static void abort_stub(struct mm_id *id) { (void)id; abort(); }
static int os_stop_workers(struct mm_id *id, unsigned int *active)
{
    (void)id;
    *active = 0;
    return 0;
}
static void os_wait_stub_stop(const unsigned long *done, unsigned long stop)
{
    check(*done == stop, "unexpected host stop wait in single-threaded model");
}
static void os_complete_stub_stop(const unsigned long *done)
{
    check(*done != 0, "stop must be published before completion");
}
static void uml_parallel_stat(unsigned int event, unsigned int value)
{
    if (event == UML_PARALLEL_MAP_SET_PTES) {
        set_count++;
        pte_width = value;
    }
}

#include "extracted.h"

#define __read_mostly
#define __ro_after_init
#ifndef __always_inline
#define __always_inline inline
#endif
#define FAULT_FLAG_WRITE 1U
#define FAULT_FLAG_ALLOW_RETRY 2U
#define FAULT_FLAG_KILLABLE 4U
#define FAULT_FLAG_INTERRUPTIBLE 8U
#define FAULT_FLAG_TRIED 16U
#define RETRY_FLAGS (FAULT_FLAG_ALLOW_RETRY | FAULT_FLAG_KILLABLE | FAULT_FLAG_INTERRUPTIBLE | FAULT_FLAG_TRIED)
#define VM_FAULT_RETRY 1U
#define VM_FAULT_COMPLETED 2U
#define VM_FAULT_ERROR 4U
#define WARN_ON_ONCE(condition) (condition)
#define pgd_addr_end(address, end) (end)
#define p4d_addr_end(address, end) (end)
#define pud_addr_end(address, end) (end)
#define pmd_addr_end(address, end) min(((address) | (2UL * 1024 * 1024 - 1)) + 1, (end))

typedef unsigned int vm_fault_t;
struct thread_struct {
    unsigned long prefault_next;
    unsigned int prefault_level;
    uint8_t write_span, write_proven, write_hint;
    bool write_short;
};
struct task_struct { struct thread_struct thread; };
struct vm_area_struct { unsigned long vm_start, vm_end; bool anonymous, userfault; };
struct stub_data {
    unsigned int spin_ticks, burst_ticks, burst_holdoff;
};

static struct task_struct model_task;
static struct task_struct *const current = &model_task;
static unsigned long next_fault, stop_before, fail_at;
static unsigned int simulated_faults;
static int slots_remaining = 96;
static vm_fault_t failure;

static unsigned int roundup_pow_of_two(unsigned int value)
{
    return 1U << (32 - __builtin_clz(value - 1));
}

static bool vma_is_anonymous(const struct vm_area_struct *vma) { return vma->anonymous; }
static bool userfaultfd_armed(const struct vm_area_struct *vma) { return vma->userfault; }
static int syscall_stub_free_slots(struct mm_id *id) { (void)id; return slots_remaining; }

static unsigned int um_prefault_scan(struct mm_struct *mm, unsigned long address,
                                    unsigned long end, bool *stop)
{
    (void)mm;
    check(address < end && end <= pmd_addr_end(address, end), "prefault scan segment");
    *stop = stop_before && stop_before < end;
    if (*stop)
        end = max(stop_before, address);
    return (end - address) >> PAGE_SHIFT;
}

static vm_fault_t handle_mm_fault(struct vm_area_struct *vma, unsigned long address,
                                  unsigned int flags, void *registers)
{
    check(!registers && address == next_fault && address < vma->vm_end && !(flags & RETRY_FLAGS),
          "speculative fault range or retry flags");
    next_fault += PAGE_SIZE;
    simulated_faults++;
    return address == fail_at ? failure : 0;
}

#include "extracted-adaptive.h"

struct oracle {
    unsigned long base;
    bool marks[TASK_PAGES], cached[TASK_PAGES];
    bool overflow, clear_holes, rebuild;
};

struct totals {
    unsigned long marks, consumed, overflow, disjoint, fallback, blocked, empty, reused, pte;
};

static struct totals totals;

static unsigned int pick(unsigned int bound)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state % bound;
}

static unsigned long address(const struct oracle *model, unsigned int page)
{
    return model->base + page * PAGE_SIZE;
}

static struct stub_ranges coalesce(const struct oracle *model, const bool *marks)
{
    struct stub_ranges result = {};
    unsigned int page = 0;
    while (page < TASK_PAGES) {
        if (!marks[page]) {
            page++;
            continue;
        }
        unsigned int begin = page;
        do {
            page++;
        } while (page < TASK_PAGES && marks[page]);
        if (result.count < STUB_MAX_RANGES)
            result.entries[result.count] = (struct stub_range){address(model, begin), address(model, page)};
        result.count++;
    }
    return result;
}

static struct stub_range envelope(const struct oracle *model)
{
    struct stub_range result = {};
    for (unsigned int page = 0; page < TASK_PAGES; page++) {
        if (!model->marks[page])
            continue;
        if (!result.end)
            result.start = address(model, page);
        result.end = address(model, page + 1);
    }
    return result;
}

static void compare_ranges(struct stub_ranges actual, struct stub_ranges expected)
{
    check(actual.count == expected.count, "range count");
    check(actual.count <= STUB_MAX_RANGES, "valid range count exceeds limit");
    for (unsigned int index = 0; index < actual.count; index++) {
        struct stub_range interval = actual.entries[index];
        check(interval.start == expected.entries[index].start, "missing/extra lower endpoint");
        check(interval.end == expected.entries[index].end, "missing/extra upper endpoint");
        check(interval.start < interval.end, "empty interval");
        if (index)
            check(actual.entries[index - 1].end < interval.start, "unordered/missed adjacent merge");
    }
}

static void compare_state(struct mm_context *ctx, const struct oracle *model)
{
    struct stub_range full = envelope(model);
    struct stub_ranges *dirty = &ctx->id.pool->dirty;
    check(ctx->clear_holes == model->clear_holes && ctx->rebuild == model->rebuild, "flags");
    check(ctx->sync_tlb_range_to == full.end, "pending upper endpoint");
    if (full.end)
        check(ctx->sync_tlb_range_from == full.start, "pending lower endpoint");
    if (model->overflow)
        check(dirty->count == STUB_MAX_RANGES + 1, "sticky overflow sentinel");
    else
        compare_ranges(*dirty, coalesce(model, model->cached));
}

static void add_range(struct mm_struct *mm, struct oracle *model, unsigned int begin, unsigned int end, bool invalidate)
{
    struct mm_context *ctx = &mm->context;
    um_tlb_mark_range(mm, address(model, begin), address(model, end), invalidate);
    memset(&model->marks[begin], true, (end - begin) * sizeof(model->marks[0]));
    if (invalidate) {
        model->clear_holes = true;
    } else if ((parallel_tune & 1) && !model->clear_holes && !model->rebuild && !model->overflow) {
        memset(&model->cached[begin], true, (end - begin) * sizeof(model->cached[0]));
        model->overflow = coalesce(model, model->cached).count > STUB_MAX_RANGES;
    }
    totals.marks++;
    compare_state(ctx, model);
}

static void take(struct mm_context *ctx, struct oracle *model, bool extend)
{
    struct stub_range full = envelope(model);
    struct stub_ranges cached = coalesce(model, model->cached);
    struct vm_ops ops = { .rebuild = !model->rebuild, .clear_holes = !model->clear_holes };
    struct stub_ranges result = {};
    bool overflow = !model->overflow;
    bool blocked = ctx->revocations || (extend && (model->clear_holes || model->rebuild));
    bool expected = !blocked && (full.end || !extend);
    check(take_worker_ranges(ctx, &ops, &result, &overflow, extend) == expected, "detach decision");
    if (blocked || !full.end) {
        check(!result.count && overflow != model->overflow && ops.rebuild != model->rebuild &&
              ops.clear_holes != model->clear_holes, "unsuccessful/empty detach changed result");
        compare_state(ctx, model);
        totals.blocked += blocked;
        totals.empty += !blocked;
        return;
    }
    check(overflow == model->overflow && ops.rebuild == model->rebuild &&
          ops.clear_holes == model->clear_holes, "detach flags mismatch");
    if (!model->rebuild && !model->clear_holes && !model->overflow && cached.count > 1) {
        compare_ranges(result, cached);
        totals.disjoint++;
    } else {
        compare_ranges(result, (struct stub_ranges){.count = 1, .entries = {full}});
        totals.fallback++;
    }
    totals.consumed++;
    totals.overflow += overflow;
    *model = (struct oracle){.base = model->base};
    compare_state(ctx, model);
}

static void directed(void)
{
    struct stub_pool pool = {};
    struct mm_struct mm = {.context = {.id.pool = &pool, .workers_quiet = true}};
    struct mm_context *ctx = &mm.context;
    struct oracle model = {};
    parallel_tune = 1;
    add_range(&mm, &model, 10, 20, false);
    add_range(&mm, &model, 2, 5, false);
    add_range(&mm, &model, 5, 10, false);
    add_range(&mm, &model, 2, 20, false);
    check(pool.dirty.count == 1, "directed bridge merge");
    take(ctx, &model, true);
    take(ctx, &model, true);
    take(ctx, &model, false);
    for (unsigned int index = 0; index <= STUB_MAX_RANGES; index++)
        add_range(&mm, &model, 2 * index, 2 * index + 1, false);
    add_range(&mm, &model, 0, TASK_PAGES, false);
    check(model.overflow && pool.dirty.count == STUB_MAX_RANGES + 1, "overflow must remain sticky until detach");
    ctx->revocations = 1;
    take(ctx, &model, false);
    ctx->revocations = 0;
    take(ctx, &model, false);
    add_range(&mm, &model, 3, 5, false);
    add_range(&mm, &model, 8, 9, false);
    add_range(&mm, &model, 7, 8, true);
    take(ctx, &model, true);
    take(ctx, &model, false);
    model.rebuild = ctx->rebuild = true;
    add_range(&mm, &model, 15, 17, false);
    take(ctx, &model, true);
    take(ctx, &model, false);
    add_range(&mm, &model, 0, 1, false);
    add_range(&mm, &model, TASK_PAGES - 1, TASK_PAGES, false);
    take(ctx, &model, false);
}

static void trial_group(void)
{
    struct stub_pool pool = {};
    struct mm_struct mm = {.context = {.id.pool = &pool, .workers_quiet = true}};
    struct mm_context *ctx = &mm.context;
    struct oracle model = {.base = (unsigned long)pick(0x6000) << 32};
    parallel_tune = pick(4);
    for (batch_number = 0; batch_number < 2; batch_number++) {
        unsigned int mode = pick(4);
        unsigned int marks = pick(30) + 1;
        ctx->rebuild = model.rebuild = pick(13) == 0;
        for (mark_number = 0; mark_number < marks; mark_number++) {
            unsigned int begin = pick(TASK_PAGES);
            unsigned int width = 1;
            switch (mode) {
            case 1:
                width += pick(5);
                break;
            case 2:
                width += pick(48);
                break;
            case 3:
                begin = (marks - mark_number - 1) * 4;
                width += pick(5);
                break;
            }
            add_range(&mm, &model, begin, min(begin + width, TASK_PAGES), pick(31) == 0);
        }
        bool extend = pick(2);
        ctx->revocations = pick(5) == 0 ? 1 + pick(8) : 0;
        take(ctx, &model, extend);
        ctx->revocations = 0;
        if (ctx->sync_tlb_range_to)
            take(ctx, &model, false);
        take(ctx, &model, true);
        take(ctx, &model, false);
        totals.reused += batch_number != 0;
    }
}

static void pfn_trial(unsigned int count)
{
    const unsigned long sentinel = ~0UL;
    const unsigned long pfn = pick(1 << 26);
    const unsigned long flags = pick(PAGE_SIZE);
    struct stub_pool pool = {};
    struct mm_struct mm = {.context = {.id.pool = &pool}};
    pte_t entries[PTE_SLOTS + 2];
    unsigned long start = ((unsigned long)pick(0x7fff) << 32) + pick(512) * PAGE_SIZE;
    for (unsigned int index = 0; index < PTE_SLOTS + 2; index++)
        entries[index] = __pte(sentinel);
    parallel_tune = 1;
    set_count = 0;
    set_ptes(&mm, start, &entries[1], __pte(pfn * PAGE_SIZE + flags), count);
    for (unsigned int index = 0; index < count; index++) {
        unsigned long value = pte_val(entries[1 + index]);
        check(value / PAGE_SIZE == pfn + index, "incorrect PTE PFN stride");
        check(value % PAGE_SIZE == (flags | _PAGE_NEEDSYNC), "PTE flags lost");
    }
    check(pte_val(entries[0]) == sentinel, "write before target PTE list");
    for (unsigned int index = count + 1; index < PTE_SLOTS + 2; index++)
        check(pte_val(entries[index]) == sentinel, "write after target PTE list");
    check(pool.dirty.count == 1 && mm.context.sync_tlb_range_from == start &&
          mm.context.sync_tlb_range_to == start + count * PAGE_SIZE && !mm.context.clear_holes,
          "set_ptes dirtied incorrect interval");
    check(pool.dirty.entries[0].start == start && pool.dirty.entries[0].end == start + count * PAGE_SIZE,
          "set_ptes cache endpoints");
    check(set_count == 1 && pte_width == count, "set_ptes width metric");
    totals.pte++;
}

static unsigned long fault_address(unsigned int page)
{
    return 2 * PAGE_SIZE + page * PAGE_SIZE;
}

static void prefault_trial(struct mm_struct *mm, struct vm_area_struct *vma, unsigned int page,
                           unsigned int flags, unsigned int extra, bool keep_lock)
{
    unsigned long address = fault_address(page);
    next_fault = address + PAGE_SIZE;
    simulated_faults = 0;
    check(um_prefault_around(mm, vma, address + 1, flags | RETRY_FLAGS) == keep_lock, "prefault lock ownership");
    check(simulated_faults == extra, "prefault window length");
}

static void legacy_prefault(struct mm_struct *mm, struct vm_area_struct *vma, unsigned long *next)
{
    const unsigned int ends[] = {1, 6, 23, 56};
    unsigned int page = 0;
    for (unsigned int index = 0; index < ARRAY_SIZE(ends); index++) {
        prefault_trial(mm, vma, page, FAULT_FLAG_WRITE, ends[index] - page - 1, true);
        check(*next == fault_address(ends[index]), "legacy next address");
        page = ends[index];
    }
}

static void adaptive_prefault(void)
{
    struct stub_pool pool = {};
    struct mm_struct mm = {};
    struct thread_struct *thread = &current->thread;
    struct vm_area_struct vma = {.vm_start = fault_address(0), .vm_end = fault_address(8192), .anonymous = true};
    legacy_prefault(&mm, &vma, &mm.context.prefault_next);
    mm.context.id.pool = &pool;
    if (PAGE_SHIFT != 12) {
        legacy_prefault(&mm, &vma, &thread->prefault_next);
        check(!thread->write_span && !thread->write_hint, "large-page write history disabled");
        return;
    }

    const unsigned int ends[] = {1, 16, 32, 64, 128, 192, 256, 320};
    unsigned int page = 0;
    for (unsigned int index = 0; index < ARRAY_SIZE(ends); index++) {
        prefault_trial(&mm, &vma, page, FAULT_FLAG_WRITE, ends[index] - page - 1, true);
        check(thread->prefault_next == fault_address(ends[index]) && thread->write_span == min(ends[index], 128U),
              "write stream boundaries and saturation");
        page = ends[index];
    }
    prefault_trial(&mm, &vma, 512, FAULT_FLAG_WRITE, 0, true);
    check(thread->write_hint == 128 && !thread->write_proven && thread->write_span == 1, "reuse proven write span");
    prefault_trial(&mm, &vma, 513, FAULT_FLAG_WRITE, 62, true);
    check(thread->prefault_next == fault_address(576) && thread->write_span == 64, "clamp reused span to 64 pages");
    prefault_trial(&mm, &vma, 600, FAULT_FLAG_WRITE, 0, true);
    prefault_trial(&mm, &vma, 650, FAULT_FLAG_WRITE, 0, true);
    check(!thread->write_hint && !thread->write_proven && thread->write_span == 1, "short stream clears stale hint");
    prefault_trial(&mm, &vma, 651, FAULT_FLAG_WRITE, 14, true);

    struct vm_area_struct next_vma = vma;
    next_vma.vm_start = fault_address(666);
    prefault_trial(&mm, &next_vma, 666, FAULT_FLAG_WRITE, 0, true);
    check(thread->write_span == 1 && thread->prefault_next == fault_address(667), "adjacent VMA starts a new stream");
    prefault_trial(&mm, &next_vma, 667, FAULT_FLAG_WRITE, 14, true);
    prefault_trial(&mm, &next_vma, 682, 0, 32, true);
    check(!thread->write_span && !thread->write_hint && !thread->write_proven, "read resets write history");
    prefault_trial(&mm, &next_vma, 715, FAULT_FLAG_WRITE, 0, true);

    *thread = (struct thread_struct){};
    vma.vm_end = fault_address(48);
    prefault_trial(&mm, &vma, 0, FAULT_FLAG_WRITE, 0, true);
    prefault_trial(&mm, &vma, 1, FAULT_FLAG_WRITE, 14, true);
    prefault_trial(&mm, &vma, 16, FAULT_FLAG_WRITE, 15, true);
    prefault_trial(&mm, &vma, 32, FAULT_FLAG_WRITE, 15, true);
    check(thread->prefault_next == vma.vm_end && thread->write_span == 48, "VMA cap bounds speculative faults");
    vma.vm_end = next_vma.vm_end;
    prefault_trial(&mm, &vma, 96, FAULT_FLAG_WRITE, 0, true);
    prefault_trial(&mm, &vma, 97, FAULT_FLAG_WRITE, 30, true);
    prefault_trial(&mm, &vma, 128, FAULT_FLAG_WRITE, 15, true);
    check(thread->write_hint == 32 && thread->write_proven == 32, "reuse at a proven 32-page boundary");

    *thread = (struct thread_struct){};
    prefault_trial(&mm, &vma, 300, FAULT_FLAG_WRITE, 0, true);
    slots_remaining = 5;
    prefault_trial(&mm, &vma, 301, FAULT_FLAG_WRITE, 4, true);
    slots_remaining = 96;
    prefault_trial(&mm, &vma, 306, FAULT_FLAG_WRITE, 1, true);
    check(thread->write_span == 8, "resume a truncated window at the next power of two");
    stop_before = fault_address(311);
    prefault_trial(&mm, &vma, 308, FAULT_FLAG_WRITE, 2, true);
    check(!thread->prefault_next && thread->write_span == 8, "early scan stop does not publish an unfilled window");
    stop_before = 0;
    prefault_trial(&mm, &vma, 311, FAULT_FLAG_WRITE, 0, true);
    fail_at = fault_address(313);
    failure = VM_FAULT_ERROR;
    prefault_trial(&mm, &vma, 312, FAULT_FLAG_WRITE, 1, true);
    check(!thread->prefault_next && thread->write_span == 1, "speculative fault error clears next address");
    fail_at = 0;

    prefault_trial(&mm, &vma, 506, FAULT_FLAG_WRITE, 0, true);
    prefault_trial(&mm, &vma, 507, FAULT_FLAG_WRITE, 14, true);
    fail_at = fault_address(523);
    failure = VM_FAULT_RETRY;
    prefault_trial(&mm, &vma, 522, FAULT_FLAG_WRITE, 1, false);
    check(!thread->prefault_next && thread->write_span == 16, "retry relinquishes mmap lock without advancing write span");
    fail_at = 0;

    um_write_prefault_bytes = 2 * PAGE_SIZE;
    prefault_trial(&mm, &vma, 800, FAULT_FLAG_WRITE, 0, true);
    prefault_trial(&mm, &vma, 801, FAULT_FLAG_WRITE, 2, true);
    check(thread->write_span == 4, "write byte limit clamps traffic");
    um_prefault_bytes = um_write_prefault_bytes = 0;
    prefault_trial(&mm, &vma, 804, FAULT_FLAG_WRITE, 0, true);

    for (unsigned int span = 0; span <= 128; span++) {
        for (unsigned int hint = 0; hint <= 128; hint++) {
            *thread = (struct thread_struct){.write_span = span, .write_hint = hint, .write_proven = 77};
            unsigned int extra = um_write_prefault(thread, true, thread->prefault_next);
            check(extra < 64 && (!span ? !extra : thread->write_proven == span), "bounded write prefetch with any reachable span and hint");
        }
    }
}

static void check_spin_backoff(struct stub_spin_state *state, const struct stub_data *worker,
                               unsigned int budget)
{
    check(!state->streak && state->backoff == budget, "miss resets the spin streak with bounded backoff");
    for (unsigned int waited = 0; waited < budget; waited++)
        check(stub_futex_spin_budget(state, worker) == 0 && state->backoff == budget - waited - 1,
              "reprobe waits honor the adaptive backoff");
    check(stub_futex_spin_budget(state, worker) == worker->spin_ticks, "reprobe uses the normal budget");
}

static void adaptive_spin(void)
{
    struct stub_data worker = {.spin_ticks = 10, .burst_ticks = 32};
    struct um_grant grant = {};
    struct mm_context context = {.stop_seq = 1};
    const struct stub_data disabled = {.burst_ticks = 32};
    const struct stub_data override = {.spin_ticks = 3};
    struct stub_spin_state state = {};

    check(stub_futex_spin_budget(&state, &worker) == 10, "spin starts with the normal budget");
    stub_futex_spin_result(&state, 1, &worker);
    check(stub_futex_spin_budget(&state, &worker) == 10, "one hit keeps the normal budget");
    stub_futex_spin_result(&state, 1, &worker);
    check(stub_futex_spin_budget(&state, &worker) == 32, "two hits allow the worker burst");
    grant_spin(&worker, &grant, &context);
    for (unsigned int quiet = 0; quiet < 32; quiet++) {
        check(stub_futex_spin_budget(&state, &worker) == 10, "recent revocation suppresses burst");
        grant_spin(&worker, &grant, &context);
    }
    check(stub_futex_spin_budget(&state, &worker) == 32, "quiet grants restore burst");
    context.stop_seq++;
    grant_spin(&worker, &grant, &context);
    grant_spin(&worker, &grant, &context);
    context.stop_seq++;
    grant_spin(&worker, &grant, &context);
    check(grant.holdoff == 32 && worker.burst_holdoff, "another stop renews holdoff");
    for (unsigned int quiet = 0; quiet < 32; quiet++)
        grant_spin(&worker, &grant, &context);
    for (unsigned int hit = 0; hit < 32; hit++)
        stub_futex_spin_result(&state, 1, &worker);
    check(state.streak == 16 && stub_futex_spin_budget(&state, &worker) == 32, "spin streak saturates");
    check(stub_futex_spin_budget(&state, &override) == 3, "explicit budget disables the burst");
    check(stub_futex_spin_budget(&state, &disabled) == 0, "zero budget overrides a burst");

    state = (struct stub_spin_state){.streak = 1};
    stub_futex_spin_result(&state, 0, &worker);
    check(stub_futex_spin_budget(&state, &disabled) == 0 && state.backoff == 16, "disabled budget leaves backoff unchanged");
    check_spin_backoff(&state, &worker, 16);

    state = (struct stub_spin_state){.streak = 7};
    stub_futex_spin_result(&state, 1, &worker);
    check(state.streak == 8 && stub_futex_spin_budget(&state, &worker) == 32, "eight hits retain the burst before a miss");
    stub_futex_spin_result(&state, 0, &worker);
    check(!state.streak && !state.backoff, "eight hits permit an immediate reprobe after a miss");
    check(stub_futex_spin_budget(&state, &worker) == 10, "immediate reprobe uses the normal budget");
    stub_futex_spin_result(&state, 0, &worker);
    check_spin_backoff(&state, &worker, 16);
    stub_futex_spin_result(&state, 1, &worker);
    check(stub_futex_spin_budget(&state, &worker) == 10, "burst requires a new streak after a miss");
    stub_futex_spin_result(&state, 1, &worker);
    check(stub_futex_spin_budget(&state, &worker) == 32, "two new hits restore the burst");

    state = (struct stub_spin_state){.streak = 8};
    context.stop_seq++;
    grant_spin(&worker, &grant, &context);
    check(grant.holdoff == 32 && stub_futex_spin_budget(&state, &worker) == 10, "revocation holds off a burst");
    stub_futex_spin_result(&state, 0, &worker);
    check_spin_backoff(&state, &worker, 16);

    state = (struct stub_spin_state){.streak = 8};
    stub_futex_spin_result(&state, 0, &override);
    check_spin_backoff(&state, &override, 16);

    for (unsigned int quiet = 0; quiet < 32; quiet++)
        grant_spin(&worker, &grant, &context);
    for (unsigned int streak = 2; streak < 8; streak++) {
        state = (struct stub_spin_state){.streak = streak};
        stub_futex_spin_result(&state, 0, &worker);
        check_spin_backoff(&state, &worker, 2);
    }
}

static void adaptive_idle(void)
{
    struct worker_idle_state state = {};

    check(UM_IDLE_MISSES >= 1 && UM_IDLE_MISSES <= 64 && UM_IDLE_BACKOFF >= 1 && UM_IDLE_BACKOFF <= 64,
          "idle miss and backoff limits");
    check(!worker_idle_probe(&state) && !state.armed && !state.misses && !state.backoff, "idle starts unarmed");
    for (unsigned int miss = 1; miss < UM_IDLE_MISSES; miss++) {
        state.armed = true;
        check(worker_idle_probe(&state) && !state.armed, "an arm permits one idle probe");
        check(!worker_idle_probe(&state), "the idle probe consumes the arm");
        worker_idle_result(&state, false);
        check(state.misses == miss && !state.backoff, "idle does not back off before the miss limit");
    }
    state.armed = true;
    check(worker_idle_probe(&state), "an idle hit can interrupt the miss streak");
    worker_idle_result(&state, true);
    check(!state.misses && !state.backoff, "idle hit clears the miss streak");

    for (unsigned int miss = 1; miss <= UM_IDLE_MISSES; miss++) {
        state.armed = true;
        check(worker_idle_probe(&state) && !state.armed, "idle still probes after an intervening hit");
        worker_idle_result(&state, false);
        check(state.misses == (miss < UM_IDLE_MISSES ? miss : 0) &&
              state.backoff == (miss < UM_IDLE_MISSES ? 0 : UM_IDLE_BACKOFF),
              "consecutive idle misses at the limit start backoff");
    }
    for (unsigned int remaining = UM_IDLE_BACKOFF; remaining > 0; remaining--) {
        check(!worker_idle_probe(&state) && state.backoff == remaining, "unarmed idle does not consume backoff");
        state.armed = true;
        check(!worker_idle_probe(&state) && !state.armed && state.backoff == remaining - 1,
              "each armed idle skip consumes one backoff slot");
    }
    check(!worker_idle_probe(&state), "ending idle backoff does not arm a probe");
    state.armed = true;
    check(worker_idle_probe(&state) && !state.armed, "the next armed idle resumes probing after backoff");
    worker_idle_result(&state, true);
    check(!state.misses && !state.backoff, "idle resumes with no misses or backoff");
}

#define NSEC_PER_USEC 1000

static struct worker_idle_state worker_idle;
static struct {
    unsigned int timer_at, resched_at, relaxes, clock_reads, polls, elapsed_records;
    unsigned long long elapsed;
    bool hit;
} idle_model;

static unsigned long long idle_clock(void)
{
    idle_model.clock_reads++;
    return 1ULL + idle_model.relaxes;
}

static void idle_relax(void)
{
    check(idle_model.relaxes < UM_IDLE_POLL_NS, "idle polling runs beyond its time budget");
    idle_model.relaxes++;
}

static void idle_record_elapsed(unsigned long long start)
{
    idle_model.elapsed_records++;
    idle_model.elapsed = idle_clock() - start;
}

static void idle_record_poll(bool hit)
{
    idle_model.polls++;
    idle_model.hit = hit;
}

#define this_cpu_ptr(state) (state)
#define need_resched() (idle_model.relaxes >= idle_model.resched_at)
#define timer_alarm_pending() (idle_model.relaxes >= idle_model.timer_at)
#define cpu_relax() idle_relax()
#define os_nsecs() idle_clock()
#define uml_parallel_stats_enabled() true
#undef uml_parallel_elapsed
#define uml_parallel_elapsed(event, start) idle_record_elapsed(start)
#define uml_parallel_stat(event, hit) idle_record_poll(hit)
#include "extracted-idle.h"
#undef uml_parallel_stat
#undef uml_parallel_elapsed
#undef uml_parallel_stats_enabled
#undef os_nsecs
#undef cpu_relax
#undef timer_alarm_pending
#undef need_resched
#undef this_cpu_ptr

static void idle_poll_trials(void)
{
    static const struct {
        const char *description;
        bool armed, hit;
        unsigned int backoff, timer_at, resched_at, elapsed;
    } trials[] = {
        {"unarmed idle does not read the clock", false, false, 1, ~0U, ~0U, 0},
        {"idle backoff does not read the clock", true, false, 1, ~0U, ~0U, 0},
        {"pending timer avoids idle polling", true, false, 0, 0, ~0U, 0},
        {"pending reschedule avoids idle polling", true, false, 0, ~0U, 0, 0},
        {"timer interrupts idle polling", true, false, 0, 2, ~0U, 2},
        {"reschedule interrupts idle polling", true, true, 0, ~0U, 3, 3},
        {"idle polling stops at its budget", true, false, 0, ~0U, ~0U, UM_IDLE_POLL_NS},
    };

    for (unsigned int index = 0; index < ARRAY_SIZE(trials); index++) {
        const typeof(trials[0]) *trial = &trials[index];
        worker_idle = (struct worker_idle_state){.armed = trial->armed, .misses = UM_IDLE_MISSES - 1,
                                                .backoff = trial->backoff};
        idle_model = (typeof(idle_model)){.timer_at = trial->timer_at, .resched_at = trial->resched_at};
        arch_cpu_idle_enter();
        check(!worker_idle.armed && idle_model.relaxes == trial->elapsed, trial->description);
        if (trial->elapsed) {
            check(idle_model.clock_reads > 0 && idle_model.polls == 1 && idle_model.elapsed_records == 1 &&
                  idle_model.elapsed == trial->elapsed && idle_model.hit == trial->hit &&
                  !worker_idle.misses && worker_idle.backoff == (trial->hit ? 0 : UM_IDLE_BACKOFF), trial->description);
        } else {
            check(!idle_model.clock_reads && !idle_model.polls && !idle_model.elapsed_records &&
                  worker_idle.misses == UM_IDLE_MISSES - 1 &&
                  worker_idle.backoff == (trial->armed ? 0 : trial->backoff), trial->description);
        }
    }
}

#undef NSEC_PER_USEC

int main(void)
{
    directed();
    for (unsigned int width = 1; width <= PTE_SLOTS; width++)
        pfn_trial(width);
    for (group_number = 1; group_number <= RANDOM_GROUPS; group_number++) {
        trial_group();
        pfn_trial(1 + pick(PTE_SLOTS));
    }
    check(totals.overflow && totals.disjoint && totals.fallback && totals.blocked && totals.empty && totals.reused,
          "coverage counters");
    printf("PASS pages=%lu seed=0x%08x groups=%u marks=%lu consumed=%lu overflow=%lu disjoint=%lu fallback=%lu "
           "blocked=%lu empty=%lu reused=%lu pfn_trials=%lu\n", PAGE_SIZE, SEED, RANDOM_GROUPS, totals.marks,
           totals.consumed, totals.overflow, totals.disjoint, totals.fallback, totals.blocked, totals.empty,
           totals.reused, totals.pte);
    adaptive_prefault();
    adaptive_spin();
    adaptive_idle();
    idle_poll_trials();
    printf("PASS adaptive pages=%lu prefault=%s futex-spin idle-poll\n", PAGE_SIZE,
           PAGE_SHIFT == 12 ? "legacy-and-write-stream" : "legacy");
    return 0;
}
