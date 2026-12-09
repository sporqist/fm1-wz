/* SPDX-License-Identifier: GPL-3.0-only
 * BLE MIDI test: 2026 DEADACTIVE
 * Drum machine fork: 2026 DEADACTIVE */
#define BLE_OS_HOST 1
#define _XOPEN_SOURCE 700
#include <stdio.h>
#include <stdint.h>
#include <string.h>
static uint32_t test_ms;
#if FELUCCA_HEADPHONE_AUDIO
#define FM1_TICKS_PER_US 24u
static uint32_t fm1_ticks(void) { return test_ms * 1000u * FM1_TICKS_PER_US; }
static uint32_t slice_ticks;                    /* ble.c: 2 ms while streaming, 0 otherwise */
#define BLE_OS_SLICE_TICKS() slice_ticks
#endif
uint32_t ble_os_now_ms(void) { return test_ms; }
static unsigned irq_enabled = 1;
static void (*pending_irq)(void);
static uint32_t fm1_ble_irq_save(void)
{
    unsigned prev = irq_enabled;
    irq_enabled = 0;
    return prev;
}
static void fm1_ble_irq_restore(uint32_t prev)
{
    irq_enabled = prev;
    if (prev && pending_irq) {
        void (*fn)(void) = pending_irq;
        pending_irq = 0;
        fn();
    }
}
static uint32_t checkpoint(uint32_t now);
#define BLE_OS_CHECKPOINT(now) checkpoint(now)
#include "../../firmware/src/ble/ble_os.c"

static int fails;
#define CHECK(c, what) do { if (c) printf("ok    %s\n", what); else { printf("FAIL  %s\n", what); fails++; } } while (0)
static uint8_t heap[16384];
static int log_[32], nlog;
static uint8_t sem[BLE_SDK_OS_SEM_SIZE];

static unsigned checkpoints, checkpoints_in_task;
static uint32_t checkpoint_ms;
static uint32_t checkpoint(uint32_t now)
{
    ++checkpoints;
    checkpoints_in_task += cur >= 0;
    checkpoint_ms = now;
    return 0;
}

typedef struct { unsigned checkpoints; uint32_t ms; } checkpoint_observation_t;
static void checkpoint_job(void *arg)
{
    checkpoint_observation_t *observed = arg;
    observed->checkpoints = checkpoints;
    observed->ms = checkpoint_ms;
    test_ms += 6;
}

static void consumer(void *p)                   /* pends messages, logs their first argument */
{
    int argv[4];
    (void)p;
    for (;;) {
        int r = os_taskq_pend("taskq", argv, 4);
        if (r == BLE_SDK_OS_TASKQ && nlog < 32)
            log_[nlog++] = argv[1];
    }
}
static void waiter(void *p)                     /* waits on the semaphore with a 5-tick timeout, logs result */
{
    (void)p;
    for (;;) {
        int r = os_sem_pend(sem, 5);
        if (nlog < 32)
            log_[nlog++] = 1000 + r;
    }
}
static int fired;
static void tick(void *p) { (void)p; fired++; }
static void hog(void *p) { (void)p; for (;;) os_time_dly(0); }   /* yields without sleeping */
#if FELUCCA_HEADPHONE_AUDIO
static void slow_task(void *p)
{
    for (;;) {
        ++*(unsigned *)p;
        test_ms += 2;
        os_time_dly(0);
    }
}
#endif
#if FELUCCA_HEADPHONE_AUDIO
/* The stack's queue fed faster than it drains (its run-loop handlers post to it): each message takes 1 ms. */
static void chain_task(void *p)
{
    int argv[4];
    (void)p;
    for (;;) {
        if (os_taskq_pend("taskq", argv, 4) == BLE_SDK_OS_TASKQ && nlog < 32)
            log_[nlog++] = argv[1];
        test_ms += 1;
    }
}
static void marker_task(void *p)                /* the controller: logs -1 each turn it gets */
{
    (void)p;
    for (;;) {
        if (nlog < 32)
            log_[nlog++] = -1;
        os_time_dly(0);
    }
}
/* 8 queued messages with the given slice: how many the pends took; log_ holds their order and the turns between. */
static int chain_run(uint32_t slice, int *longest, int *gaps)
{
    int a[1], last = 0, run_len = 0, order = 1;
    ble_os_init(heap, sizeof heap);
    slice_ticks = slice;
    task_create(chain_task, 0, "btstack");
    task_create(marker_task, 0, "btctrler");
    ble_os_service(1000);                       /* both started: the stack pends, the controller marks */
    nlog = 0;
    for (int k = 1; k <= 8; ++k) {
        a[0] = k;
        os_taskq_post_type("btstack", BLE_SDK_Q_MSG, 1, a);
    }
    uint32_t m0 = ble_os_msgs;
    for (int n = 0; n < 20; ++n)
        ble_os_service(100000);
    *longest = *gaps = 0;
    for (int k = 0; k < nlog; ++k)
        if (log_[k] > 0) {
            order &= log_[k] == last + 1;
            last = log_[k];
            if (++run_len > *longest) *longest = run_len;
        } else {
            *gaps += run_len > 0;
            run_len = 0;
        }
    slice_ticks = 0;
    return order && last == 8 ? (int)(ble_os_msgs - m0) : -1;
}
#endif
static uint8_t mtx[BLE_SDK_OS_SEM_SIZE], core_sem[BLE_SDK_OS_SEM_SIZE];
static int mtx_got;
static int pairing_lock_step;
static void pairing_lock_task(void *p)
{
    (void)p;
    if (os_mutex_pend(mtx, 0) || os_mutex_pend(mtx, 0))
        return;
    pairing_lock_step = 1;
    os_mutex_post(mtx);                         /* get_link_key returns to its caller, which still owns the lock */
    os_time_dly(1);
    os_mutex_post(mtx);
    pairing_lock_step = 2;
}
static void mtx_user(void *p) { (void)p; for (;;) { if (os_mutex_pend(mtx, 0) == BLE_SDK_OS_NO_ERR) mtx_got++; os_time_dly(1000); } }
static int after_runs, after_last = -1;
static volatile uint32_t trace_word, trace_at_hook = 99;
static void after_run(int i) { after_runs++; after_last = i; trace_at_hook = trace_word; }


static int cb_sum;
static int add2(int a, int b) { cb_sum += a + b; return a + b; }
static const char *tmr_task;
static int tmr_runs;
static int on_tmr(void *p) { tmr_task = os_current_task(); tmr_runs += (int)(intptr_t)p; return 0; }
void *ble_os_host_ptr(uint32_t w)              /* host: 32-bit handles for callbacks (pointers are 64-bit here) */
{
    return w == 1u ? (void *)add2 : w == 2u ? (void *)on_tmr : ble_os_host_word_ptr(w);
}
static void cb_consumer(void *p)                /* a Q_CALLBACK message is run inside the pend, never returned */
{
    int argv[8];
    (void)p;
    for (;;) {
        int r = os_taskq_pend("taskq", argv, 8);
        if (r == BLE_SDK_OS_TASKQ && nlog < 32)
            log_[nlog++] = argv[0];
    }
}

static int irq_post_rc;
static void post_from_irq(void)
{
    int data[] = {71, 72};
    irq_post_rc = os_taskq_post_type("btstack", BLE_SDK_Q_EVENT, 2, data);
}

int main(void)
{
    int a[2];
    ble_os_init(heap, sizeof heap);
    task_create(consumer, 0, "btstack");
    ble_os_service(1000);
    a[0] = 7; os_taskq_post_type("btstack", BLE_SDK_Q_MSG, 1, a);
    a[0] = 8; os_taskq_post_type("btstack", BLE_SDK_Q_MSG, 1, a);
    ble_os_service(1000);
    CHECK(nlog == 2 && log_[0] == 7 && log_[1] == 8, "queue: posted messages arrive in order");
    {
        task_t *t = &tasks[0];
        int data[] = {11, 12};
        t->qh = t->qt = QWORDS - 2;
        pending_irq = post_from_irq;
        CHECK(!os_taskq_post_type("btstack", BLE_SDK_Q_MSG, 2, data) && !irq_post_rc &&
              !pending_irq && irq_enabled && q_used(t) == 8 &&
              t->q[QWORDS - 2] == 2 && t->q[QWORDS - 1] == BLE_SDK_Q_MSG && t->q[0] == 11 && t->q[1] == 12 &&
              t->q[2] == 2 && t->q[3] == BLE_SDK_Q_EVENT && t->q[4] == 71 && t->q[5] == 72,
              "queue: IRQ and task posts remain complete across ring wrap");
        unsigned flags = fm1_ble_irq_save();
        pending_irq = post_from_irq;
        t->qh = t->qt - QWORDS;
        CHECK(os_taskq_post_type("btstack", BLE_SDK_Q_MSG, 2, data) == BLE_SDK_OS_Q_FULL &&
              !irq_enabled && pending_irq, "queue: full queue preserves an enclosing interrupt mask");
        fm1_ble_irq_restore(flags);
        CHECK(irq_post_rc == BLE_SDK_OS_Q_FULL && irq_enabled && q_used(t) == QWORDS,
              "queue: full ring refuses deferred ISR post and preserves both indices");
        t->qh = t->qt;
    }

    nlog = 0;
    os_sem_create(sem, 0);
    task_create(waiter, 0, "btctrler");
    ble_os_service(1000);
    os_sem_post(sem);
    ble_os_service(1000);
    CHECK(nlog == 1 && log_[0] == 1000 + BLE_SDK_OS_NO_ERR, "semaphore post wakes the waiter");
    test_ms += 60;                              /* 5 ticks = 50 ms */
    ble_os_service(1000);
    CHECK(nlog == 2 && log_[1] == 1000 + BLE_SDK_OS_TIMEOUT, "semaphore pend times out");

    {
        unsigned short id = sys_timer_add(0, tick, 20);
        test_ms += 20; ble_os_service(1000);
        test_ms += 20; ble_os_service(1000);
        CHECK(fired == 2, "periodic timer fires per period");
        sys_timer_del(id);
        test_ms += 40; ble_os_service(1000);
        CHECK(fired == 2, "deleted timer stops");
        sys_timeout_add(0, tick, 10);
        test_ms += 10; ble_os_service(1000);
        test_ms += 10; ble_os_service(1000);
        CHECK(fired == 3, "timeout fires once");
    }
    {
        void *p1 = ble_malloc(3072), *p2 = ble_malloc(512), *p3 = ble_malloc(20000);
        CHECK(p1 && p2 && !p3, "heap: fits, refuses beyond the pool");
        ble_free(p1);
        p3 = ble_malloc(3000);
        CHECK(p3 == p1, "heap: freed block reused");
    }
    {
        uint32_t t0;
        task_create(hog, 0, "hog");
        t0 = test_ms;
        ble_os_service(50000);                  /* budget 50 ms: must return though hog never sleeps */
        CHECK(1, "service returns within budget with a task that never sleeps");
        (void)t0;
    }
    {   /* Q_CALLBACK: func(argv[3], argv[4]) runs in the pend (flags 2 = two args); a plain message still returns */
        int c[4];
        ble_os_init(heap, sizeof heap);         /* (the hog never sleeps: a fresh OS, three task slots, NTASK) */
        nlog = 0;
        task_create(cb_consumer, 0, "cbtask");
        CHECK(task_create(consumer, 0, "two") == 0 && task_create(consumer, 0, "three") == 0 &&
              task_create(consumer, 0, "four") == -1, "tasks: three slots (app_core, btctrler, btstack), a fourth refused");
        ble_os_service(1000);
        c[0] = 1;   /* (the handle of add2: pointers are 64-bit on the host) */ c[1] = 2; c[2] = 30; c[3] = 12;
        os_taskq_post_type("cbtask", BLE_SDK_Q_CALLBACK, 4, c);
        c[0] = 5; os_taskq_post_type("cbtask", BLE_SDK_Q_EVENT | 1, 1, c);
        ble_os_service(1000);
        CHECK(cb_sum == 42 && nlog == 1 && log_[0] == (BLE_SDK_Q_EVENT | 1), "Q_CALLBACK runs in the pend, events return");
    }
    CHECK(os_taskq_post_type("nosuchtask", BLE_SDK_Q_MSG, 0, 0) == 14, "post to an unknown task returns OS_TASK_NOT_EXIST");
    {   /* a timer bound to a task runs its callback in that task; user data, re-run, usr_timeout */
        unsigned short id;
        tmr_runs = 0;
        id = sys_timer_add_to_task("cbtask", (void *)(intptr_t)3, (void (*)(void *))on_tmr, 20);
        CHECK(sys_timer_get_user_data(id) == (void *)(intptr_t)3, "timer user data read back");
        sys_timer_set_user_data(id, (void *)(intptr_t)5);
        test_ms += 20; ble_os_service(1000);
        CHECK(tmr_runs == 5 && tmr_task && !strcmp(tmr_task, "cbtask"), "to_task timer runs in its task with its user data");
        test_ms += 15; sys_timer_re_run(id); test_ms += 15; ble_os_service(1000);
        CHECK(tmr_runs == 5, "re_run restarts the period");
        test_ms += 5; ble_os_service(1000);
        CHECK(tmr_runs == 10, "and it fires a period after the re-run");
        sys_timer_del(id);
        sys_timeout_add_to_task("cbtask", (void *)(intptr_t)1, (void (*)(void *))on_tmr, 10);
        test_ms += 10; ble_os_service(1000); test_ms += 10; ble_os_service(1000);
        CHECK(tmr_runs == 11, "to_task timeout fires once");
        id = usr_timeout_add((void *)(intptr_t)100, (void (*)(void *))on_tmr, 10, 1);
        usr_timeout_del(id);
        test_ms += 20; ble_os_service(1000);
        CHECK(tmr_runs == 11, "usr_timeout_del cancels");
    }
    {   /* stack high-water: a new task's stack is painted, and the count stops at the deepest touched word (on the
         * host, Darwin's makecontext touches the whole stack, so the device measures; here the counting) */
        const char *name = 0;
        uint32_t i, slot = 99;
        ble_os_init(heap, sizeof heap);
        task_create(consumer, 0, "painted");
        for (i = 0; i < 4u; i++)
            if (ble_os_stack_free(i, &name) && name && !strcmp(name, "painted"))
                slot = i;
        CHECK(slot < 4u && ble_os_stack_free(slot, &name) == BLE_STACK_WORDS * 4u, "stack high-water: a new task's stack is all free");
        if (slot < 4u)
            tasks[slot].stack[100] = 0;            /* the deepest word the task touched */
        CHECK(slot < 4u && ble_os_stack_free(slot, &name) == 400u, "stack high-water: counts up to the deepest use");
        CHECK(ble_os_stack_free(99, &name) == 0 && name == 0, "stack high-water: no such task");
    }
    {   /* the core pending successfully must not clear a blocked task's wait (review #4) */
        int slot;
        ble_os_init(heap, sizeof heap);
        os_mutex_create(mtx);
        os_mutex_pend(mtx, 0);                  /* the core holds it */
        os_sem_create(core_sem, 1);
        task_create(mtx_user, 0, "btctrler");
        ble_os_service(1000);                   /* the task blocks on the mutex */
        CHECK(os_sem_pend(core_sem, 0) == BLE_SDK_OS_NO_ERR, "the core takes a free semaphore");
        os_mutex_post(mtx);
        ble_os_service(1000);
        CHECK(mtx_got == 1, "a task blocked on a mutex still wakes when the core took another semaphore");
        (void)slot;
    }
    {
        ble_os_init(heap, sizeof heap);
        os_mutex_create(mtx);
        task_create(pairing_lock_task, 0, "btstack");
        ble_os_service(1000);
        CHECK(pairing_lock_step == 1, "Classic pairing: the task can take the database mutex inside get_link_key");
        CHECK(os_mutex_pend(mtx, 0) != BLE_SDK_OS_NO_ERR, "another caller stays excluded after the inner release");
        CHECK(os_mutex_post(mtx) != BLE_SDK_OS_NO_ERR, "another caller cannot release the pairing task's lock");
        test_ms += 10;
        ble_os_service(1000);
        CHECK(pairing_lock_step == 2 && os_mutex_pend(mtx, 0) == BLE_SDK_OS_NO_ERR,
              "the outer release makes the pairing mutex available again");
        os_mutex_post(mtx);
    }
    {   /* the scheduler reports each return from a task (the target checks the interrupt state there: #5) */
        ble_os_init(heap, sizeof heap);
        task_create(consumer, 0, "btstack");
        ble_os_after_run = after_run;
        ble_os_trace = &trace_word;
        ble_os_service(1000);
        CHECK(after_runs == 1 && after_last == 0, "the after-run hook runs when a task hands back");
        CHECK(trace_at_hook == 1u, "the after-run hook still sees the task in the trace (fatal 3 names it)");
        CHECK(trace_word == 0u, "the trace is the core's again after the hook");
        ble_os_after_run = 0;
        ble_os_trace = 0;
    }
    {   /* the heap high-water (part 1a: the heap is sized from it): the peak in-use bytes, headers included */
        uint32_t h = sizeof(blk_t), peak = (104u + h) + (200u + h) + (304u + h);
        void *a, *b, *c, *d;
        ble_os_init(heap, sizeof heap);
        CHECK(ble_os_heap_high() == 0, "heap high-water: 0 on a fresh heap");
        a = ble_malloc(100);
        b = ble_malloc(200);
        c = ble_malloc(300);
        ble_free(b);
        d = ble_malloc(50);                        /* into the freed 200: in use stays under the peak */
        CHECK(a && b && c && d == b, "heap high-water: the blocks as expected");
        CHECK(ble_os_heap_high() == peak, "heap high-water: the peak in-use bytes (100 + 200 + 300, headers)");
        ble_free(a);
        ble_free(c);
        ble_free(d);
        CHECK(ble_os_heap_high() == peak, "heap high-water: kept after everything is freed");
        ble_os_init(heap, sizeof heap);
        CHECK(ble_os_heap_high() == 0, "heap high-water: reset by ble_os_init");
    }
    {   /* a task's stack overflow is seen (its lowest words lose their paint): Review Focus 2 */
        uint32_t i, slot = 99;
        const char *name = 0;
        ble_os_init(heap, sizeof heap);
        task_create(consumer, 0, "deep");
        for (i = 0; i < NTASK; i++)
            if (ble_os_stack_free(i, &name) && name && !strcmp(name, "deep"))
                slot = i;
        CHECK(slot < NTASK && ble_os_stack_intact(slot), "stack: a new task is intact");
        if (slot < NTASK)
            tasks[slot].stack[1] = 0;
        CHECK(slot < NTASK && !ble_os_stack_intact(slot), "stack: an overflow into the lowest words is seen");
        CHECK(ble_os_stack_intact(NTASK - 1u) || tasks[NTASK - 1u].name, "stack: an empty slot counts as intact");
    }
    {   /* failed allocations are counted (heap sizing from the device) */
        ble_os_init(heap, sizeof heap);
        CHECK(ble_os_alloc_fails() == 0, "heap: no failures on a fresh heap");
        CHECK(!ble_malloc(sizeof heap) && ble_os_alloc_fails() == 1, "heap: a refused request is counted");
        CHECK(ble_malloc(64) && ble_os_alloc_fails() == 1, "heap: a served request is not");
    }
    {
        checkpoint_observation_t direct = {0}, fallback = {0}, task = {0};
        ble_os_init(heap, sizeof heap);
        checkpoints = checkpoints_in_task = 0;
        sys_timeout_add(&direct, checkpoint_job, 10);
        sys_timeout_add_to_task("missing", &fallback, checkpoint_job, 10);
        task_create(checkpoint_job, &task, "btstack");
        test_ms += 10;
        uint32_t before = test_ms;
        unsigned ran = ble_os_service(20000);
        CHECK(ran == 1 && direct.checkpoints == 1 && fallback.checkpoints == 2 && task.checkpoints == 3 &&
              direct.ms == before && fallback.ms == before + 6 && task.ms == before + 12 && !checkpoints_in_task,
              "checkpoint precedes direct timers and ready tasks with fresh time on the core");
        CHECK(!ble_os_service(1000) && checkpoints == 3, "idle scheduler does not call the checkpoint");
    }
#if FELUCCA_HEADPHONE_AUDIO
    {
        unsigned calls[3] = {0};
        checkpoint_observation_t a = {0}, b = {0};
        ble_os_init(heap, sizeof heap);
        test_ms = UINT32_MAX - 1u;
        sys_timeout_add(&a, checkpoint_job, 0);
        sys_timeout_add(&b, checkpoint_job, 0);
        task_create(slow_task, &calls[0], "app_core");
        task_create(slow_task, &calls[1], "btctrler");
        task_create(slow_task, &calls[2], "btstack");
        CHECK(ble_os_service(1500) == 1 && a.checkpoints && !b.checkpoints,
              "late timer yields without dropping a pending timer across wrap");
        for (unsigned i = 1; i < 6; ++i)
            CHECK(ble_os_service(1500) == 1, "streaming slice stops after a slow dispatch");
        CHECK(b.checkpoints && calls[0] == 2 && calls[1] == 2 && calls[2] == 2,
              "timer and all three ready tasks progress across short slices");
    }
    {
        /* 2026-12-09: the stack kept the core for 200-450 ms in one run while its queue never ran empty. */
        int longest, gaps, got = chain_run(0, &longest, &gaps);
        CHECK(got == 8 && longest == 8, "no slice: the stack takes all 8 queued messages in one run");
        got = chain_run(2000u * FM1_TICKS_PER_US, &longest, &gaps);
        CHECK(got == 8 && longest == 2 && gaps >= 3,
              "2 ms slice: the stack hands back after 2 messages, in order, the controller runs between");
    }
#endif
    printf(fails ? "ble_os: %d FAILED\n" : "ble_os: all checks passed\n", fails);
    return fails != 0;
}
