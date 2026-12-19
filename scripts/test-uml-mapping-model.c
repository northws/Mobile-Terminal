#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "extracted-types.h"

#define PAGE_SIZE (1UL << PAGE_SHIFT)
#define min(left, right) ((left) < (right) ? (left) : (right))
#define max(left, right) ((left) > (right) ? (left) : (right))
#define scoped_guard(kind, lock) for (bool scoped = ((void)(lock), true); scoped; scoped = false)
#define guard(kind) (void)
#define WRITE_ONCE(target, value) ((target) = (value))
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

struct stub_pool { struct stub_ranges dirty; };
struct mm_id { struct stub_pool *pool; };
struct mm_context {
    struct mm_id id;
    unsigned long sync_tlb_range_from, sync_tlb_range_to, stop_seq, stop_done;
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
static void uml_parallel_stat(unsigned int event, unsigned int value)
{
    if (event == UML_PARALLEL_MAP_SET_PTES) {
        set_count++;
        pte_width = value;
    }
}

#include "extracted.h"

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
    return 0;
}
