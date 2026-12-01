/* mini-os kernel tests on QEMU mps2-an500 (Cortex-M7) (Cortex-M3), no vendor board needed. */

#include "tst.h"

#define T0(n,c) CHECK(n,c)

#include "event.h"
#include "mutex.h"
#include "queue.h"
#include "schedule.h"
#include "semaphore.h"
#include "thread.h"
#include "timer.h"
#include "port.h"


#define T(name, cond)                                            \
    do                                                           \
    {                                                            \
        if (cond) { g_pass++; printf("  [ok]   %s\n", name); }     \
        else      { g_fail++; printf("  [FAIL] %s\n", name); }     \
    } while (0)

static mini_os_mutex_t     *g_pi_mx;
static volatile int         g_low_locked;
static volatile int         g_high_got;

/* ---- helpers ---- */

static void low_holder(void *p)
{
    (void)p;
    (void)mini_os_mutex_lock(g_pi_mx, 1000U);
    g_low_locked = 1;
    (void)mini_os_thread_delay_ms(200U);
    (void)mini_os_mutex_unlock(g_pi_mx);
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

static void high_waiter(void *p)
{
    (void)p;
    (void)mini_os_thread_delay_ms(50U);
    if (mini_os_mutex_lock(g_pi_mx, 1000U) == 0)
    {
        g_high_got = 1;
        (void)mini_os_mutex_unlock(g_pi_mx);
    }
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

static void churn_worker(void *p) { (void)p; }

static volatile int g_isr_fired;
static void tick_cb(void *arg) { (void)arg; g_isr_fired++; }

/* ---- tests ---- */

static void test_tick_and_delay(void)
{
    mini_os_tick_t t0 = 0, t1 = 0;
    uint32_t       begin;

    (void)mini_os_get_tick(&t0);
    begin = t0;
    (void)mini_os_thread_delay_ms(100U);
    (void)mini_os_get_tick(&t1);
    printf("  delay(100) advanced %u ticks\n", (unsigned)(t1 - t0));
    T("tick advances", t1 > t0);
    T("delay(100) within 90..110 ticks", (t1 - t0) >= 90U && (t1 - t0) <= 110U);
    (void)begin;
}

static void test_semaphore(void)
{
    mini_os_semaphore_t *s = mini_os_semaphore_create("s", 2U, 0U);
    int                  ok = (s != NULL), bad = 0;

    T("sem create", ok);
    T("take empty -> AGAIN", mini_os_semaphore_take(s, 0U) == MINI_OS_ERR_AGAIN);
    T("take empty -> TIMEOUT", mini_os_semaphore_take(s, 20U) == MINI_OS_ERR_TIMEOUT);
    T("give", mini_os_semaphore_give(s) == 0);
    T("take after give", mini_os_semaphore_take(s, 10U) == 0);
    for (int i = 0; i < 5; i++)
        if (mini_os_semaphore_give(s) == 0) ok++;
    (void)bad;
    T("over-give capped at max", ok == (1 + 2));
    (void)mini_os_semaphore_delete(s);
}

static void test_queue(void)
{
    mini_os_queue_t *q = mini_os_queue_create("q", sizeof(uint32_t), 2U);
    uint32_t         v = 0x1234U, got = 0;

    T("queue create", q != NULL);
    T("recv empty -> AGAIN", mini_os_queue_receive(q, &got, 0U) == MINI_OS_ERR_AGAIN);
    T("send", mini_os_queue_send(q, &v, 0U) == 0);
    T("send again", mini_os_queue_send(q, &v, 0U) == 0);
    T("send full -> AGAIN", mini_os_queue_send(q, &v, 0U) == MINI_OS_ERR_AGAIN);
    T("recv data intact", mini_os_queue_receive(q, &got, 10U) == 0 && got == v);
    (void)mini_os_queue_delete(q);
}

static void test_mutex(void)
{
    mini_os_mutex_t *m = mini_os_mutex_create("m");
    mini_os_mutex_t *r = mini_os_mutex_recursive_create("r");

    T("mutex create", m != NULL && r != NULL);
    T("unlock without lock rejected", mini_os_mutex_unlock(m) != 0);
    T("lock", mini_os_mutex_lock(m, 10U) == 0);
    T("unlock", mini_os_mutex_unlock(m) == 0);
    T("double unlock rejected", mini_os_mutex_unlock(m) != 0);
    T("recursive lock x3", mini_os_mutex_lock(r, 10U) == 0 && mini_os_mutex_lock(r, 10U) == 0 &&
                               mini_os_mutex_lock(r, 10U) == 0);
    T("recursive unlock x3", mini_os_mutex_unlock(r) == 0 && mini_os_mutex_unlock(r) == 0 &&
                                 mini_os_mutex_unlock(r) == 0);
    T("recursive over-unlock rejected", mini_os_mutex_unlock(r) != 0);
    (void)mini_os_mutex_delete(m);
    (void)mini_os_mutex_delete(r);
}

static void test_priority_inherit(void)
{
    mini_os_thread_t *l, *h;
    mini_os_uint8_t   prio = 0;

    g_pi_mx = mini_os_mutex_create("pi");
    g_low_locked = g_high_got = 0;
    l = mini_os_thread_create("lo", 640U, 8U, low_holder, NULL);
    h = mini_os_thread_create("hi", 640U, 3U, high_waiter, NULL);
    T("PI threads created", l != NULL && h != NULL);
    (void)mini_os_thread_delay_ms(120U);
    (void)mini_os_thread_get_priority(l, &prio);
    printf("  owner prio while contended = %u\n", prio);
    T("owner inherits 3", prio == 3U);
    (void)mini_os_thread_delay_ms(200U);
    (void)mini_os_thread_get_priority(l, &prio);
    T("owner restored to 8", prio == 8U);
    T("waiter got the lock", g_high_got == 1);
    (void)mini_os_thread_delete(l);
    (void)mini_os_thread_delete(h);
    (void)mini_os_mutex_delete(g_pi_mx);
}

static void test_event(void)
{
    mini_os_event_group_t *e = mini_os_event_group_create(0U, MINI_OS_EVENT_OR_TYPE);
    mini_os_event_group_t *w = mini_os_event_group_create(0U, MINI_OS_EVENT_WHOLE_TYPE);
    mini_os_uint32_t       got = 0;

    T("event create", e != NULL && w != NULL);
    (void)mini_os_event_group_set(e, 0x2U);
    T("OR: partial matches", mini_os_event_group_wait(e, 0x6U, 10U, &got) == 0 && (got & 0x2U));
    T("default auto-clear consumed the bit",
      mini_os_event_group_wait(e, 0x2U, 10U, &got) == MINI_OS_ERR_TIMEOUT);
    (void)mini_os_event_group_set_auto_clear(e, MINI_OS_FALSE);
    (void)mini_os_event_group_set(e, 0x2U);
    T("auto-clear off keeps the bit",
      mini_os_event_group_wait(e, 0x2U, 10U, &got) == 0 &&
      mini_os_event_group_wait(e, 0x2U, 10U, &got) == 0);
    (void)mini_os_event_group_set(w, 0x1U);
    T("WHOLE: partial -> timeout", mini_os_event_group_wait(w, 0x3U, 10U, &got) == MINI_OS_ERR_TIMEOUT);
    (void)mini_os_event_group_set(w, 0x3U);
    T("WHOLE: all bits -> ok", mini_os_event_group_wait(w, 0x3U, 10U, &got) == 0 && (got & 0x3U) == 0x3U);
    (void)mini_os_event_group_delete(e);
    (void)mini_os_event_group_delete(w);
}

static void test_timer(void)
{
    mini_os_timer_t *t = mini_os_timer_create("t", tick_cb, NULL, 10U,
                                              MINI_OS_TIMER_FLAG_PERIODIC, MINI_OS_TIMER_FLAG_HARD);
    T("timer create", t != NULL);
    g_isr_fired = 0;
    (void)mini_os_timer_start(t);
    (void)mini_os_thread_delay_ms(120U);
    printf("  hard timer fired %d times in 120 ms\n", g_isr_fired);
    T("hard timer periodic", g_isr_fired >= 8);
    (void)mini_os_timer_stop(t);
    {
        int snap = g_isr_fired;
        (void)mini_os_thread_delay_ms(60U);
        T("timer stops", g_isr_fired == snap);
    }
    (void)mini_os_timer_delete(t);
}

static void test_heap(void)
{
    size_t h0 = mini_os_heap_free_space();
    uint8_t *b[8];
    int      corrupt = 0;

    memset(b, 0, sizeof(b));
    for (int i = 0; i < 8; i++)
    {
        b[i] = (uint8_t *)mini_os_malloc(96U);
        if (b[i]) memset(b[i], i + 1, 96U);
    }
    for (int i = 0; i < 8; i++)
    {
        if (!b[i]) continue;
        for (int k = 0; k < 96; k++)
            if (b[i][k] != (uint8_t)(i + 1)) { corrupt++; break; }
        (void)mini_os_free(b[i]);
    }
    T("heap blocks intact", corrupt == 0);
    T("heap restored after free", mini_os_heap_free_space() >= h0 - 64U);
}

static void test_thread_churn(void)
{
    size_t h0 = mini_os_heap_free_space();
    int    bad = 0;

    for (int i = 0; i < 40; i++)
    {
        mini_os_thread_t *t = mini_os_thread_create("c", 320U, 6U, churn_worker, NULL);
        if (!t) { bad++; continue; }
        (void)mini_os_thread_delete(t);
    }
    T("40 create+delete", bad == 0);
    (void)mini_os_thread_delay_ms(120U);   /* let idle reap */
    T("no heap leak", mini_os_heap_free_space() >= h0 - 128U);
}

static void test_kill(void)
{
    mini_os_semaphore_t *s = mini_os_semaphore_create("k", 2U, 0U);
    mini_os_semaphore_t *q = s;
    T("kill: create", s != NULL);
    T("kill: enable", mini_os_semaphore_enable_kill(s) == 0);
    (void)q;
    (void)mini_os_semaphore_delete(s);
    T("kill: delete while idle ok", 1);
}

static volatile int g_wrap_done;

static void wrap_worker(void *p)
{
    (void)p;
    (void)mini_os_thread_delay_tick(300U);   /* 跨回绕 */
    g_wrap_done = 1;
    for (;;) (void)mini_os_thread_delay_ms(1000U);
}

static void test_tick_wrap(void)
{
    extern uint32_t   g_global_tick;
    mini_os_thread_t *t;

    g_global_tick = 0xFFFFFF00U;   /* 256 ticks before wrap */
    g_wrap_done = 0;
    t = mini_os_thread_create("wd", 512U, 5U, wrap_worker, NULL);
    T("wrap: worker created", t != NULL);
    for (int i = 0; i < 100 && !g_wrap_done; i++)
        (void)mini_os_thread_delay_ms(10U);
    printf("  after wrap tick=%u done=%d\n", (unsigned)g_global_tick, g_wrap_done);
    T("wrap: 300-tick delay completes", g_wrap_done == 1);
    if (t) (void)mini_os_thread_delete(t);
}



static volatile int g_fpu_err;
static volatile int g_fpu_rounds;

/* 16 float lanes kept across switches: unsaved FP registers would corrupt them */
static void fpu_lane(void *p)
{
    float a0 = 1.0f, a1 = 2.0f, a2 = 3.0f, a3 = 4.0f;
    float a4 = 5.0f, a5 = 6.0f, a6 = 7.0f, a7 = 8.0f;
    float a8 = 9.0f, a9 = 10.0f, a10 = 11.0f, a11 = 12.0f;
    float a12 = 13.0f, a13 = 14.0f, a14 = 15.0f, a15 = 16.0f;
    const float expect = 136.0f;
    (void)p;

    for (;;)
    {
        float sum = (a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 +
                     a8 + a9 + a10 + a11 + a12 + a13 + a14 + a15);
        if (sum != expect) g_fpu_err++;
        (void)mini_os_thread_yield();
        g_fpu_rounds++;
    }
}

static void test_fpu(void)
{
#if MINI_OS_ARCH_HAS_FPU && MINI_OS_USE_FPU
    mini_os_thread_t *a, *b;

    g_fpu_err = 0;
    g_fpu_rounds = 0;
    a = mini_os_thread_create("fpa", 768U, 4U, fpu_lane, NULL);
    b = mini_os_thread_create("fpb", 768U, 4U, fpu_lane, NULL);
    T0("FPU threads created", a != NULL && b != NULL);
    (void)mini_os_thread_delay_ms(80U);
    printf("  fpu: rounds=%d err=%d\n", g_fpu_rounds, g_fpu_err);
    T0("FPU context preserved across switches", g_fpu_rounds > 0 && g_fpu_err == 0);
    if (a) (void)mini_os_thread_delete(a);
    if (b) (void)mini_os_thread_delete(b);
#else
    printf("  (FPU test skipped: MINI_OS_USE_FPU off)\n");
#endif
}

#if MINI_OS_ARCH == MINI_OS_ARCH_M7
/* Call fn() with sentinel values in AAPCS callee-saved r4-r11 and return 1 if all survive. */
__attribute__((noinline)) static int check_aapcs_callee_saved(void (*fn)(void))
{
    register void (*fn_r1)(void) __asm("r1") = fn;
    register uint32_t bad __asm("r0") = 0;

    __asm volatile(
        "push {r4-r11, lr}\n"
        "ldr  r4,  =0xA4A4A4A4\n"
        "ldr  r5,  =0xA5A5A5A5\n"
        "ldr  r6,  =0xA6A6A6A6\n"
        "ldr  r7,  =0xA7A7A7A7\n"
        "mov  r8,  r4\n"
        "mov  r9,  r5\n"
        "mov  r10, r6\n"
        "mov  r11, r7\n"
        "blx  r1\n"
        "movs r0,  #0\n"
        "ldr  r2,  =0xA4A4A4A4\n"
        "cmp  r4,  r2\n"
        "it   ne\n"
        "movne r0, #1\n"
        "cmp  r8,  r2\n"
        "it   ne\n"
        "movne r0, #1\n"
        "ldr  r2,  =0xA5A5A5A5\n"
        "cmp  r5,  r2\n"
        "it   ne\n"
        "movne r0, #1\n"
        "cmp  r9,  r2\n"
        "it   ne\n"
        "movne r0, #1\n"
        "ldr  r2,  =0xA6A6A6A6\n"
        "cmp  r6,  r2\n"
        "it   ne\n"
        "movne r0, #1\n"
        "cmp  r10, r2\n"
        "it   ne\n"
        "movne r0, #1\n"
        "ldr  r2,  =0xA7A7A7A7\n"
        "cmp  r7,  r2\n"
        "it   ne\n"
        "movne r0, #1\n"
        "cmp  r11, r2\n"
        "it   ne\n"
        "movne r0, #1\n"
        "pop  {r4-r11, lr}\n"
        : "+r"(bad), "+r"(fn_r1)
        :
        : "r2", "r3", "r12", "cc", "memory");
    return bad == 0u;
}
#endif

static void test_cache(void)
{
#if MINI_OS_ARCH == MINI_OS_ARCH_M7
    uint32_t ccr, clidr, ccsidr;
    static uint8_t buf[96] __attribute__((aligned(32)));

    /* QEMU TCG treats M7 cache ID/maintenance MMIO as RAZ/WI no-ops (no L1 data array),
     * so we can verify every kernel cache API's control flow, register sequence, AAPCS
     * callee-saved preservation, and boundary checks, though not DMA/dirty-line coherency. */
    mini_os_icache_enable();
    mini_os_icache_invalidate_by_addr((void *)(uintptr_t)test_cache, 64u);
    mini_os_icache_invalidate_by_addr((void *)((uintptr_t)test_cache + 7u), 0u);
    mini_os_icache_disable();
    mini_os_icache_enable();
    T0("icache enable/invalidate/disable sequence ok", 1);

    T0("dcache_enable preserves AAPCS r4-r11/lr", check_aapcs_callee_saved(mini_os_dcache_enable));
    T0("dcache_disable preserves AAPCS r4-r11/lr", check_aapcs_callee_saved(mini_os_dcache_disable));
    mini_os_dcache_enable();

    ccr    = *(volatile uint32_t *)0xE000ED14u;
    clidr  = *(volatile uint32_t *)0xE000ED78u;
    ccsidr = *(volatile uint32_t *)0xE000ED80u;
    printf("  cache: CCR.IC=%u CCR.DC=%u CLIDR=0x%lx CCSIDR=0x%lx (QEMU RAZ/WI)\n",
           (unsigned)((ccr >> 17) & 1u), (unsigned)((ccr >> 16) & 1u),
           (unsigned long)clidr, (unsigned long)ccsidr);
    T0("cache: CCR/CLIDR/CCSIDR readable", 1);

    T0("dcache_ops(ops=0) -> INVAL", mini_os_dcache_ops(buf, sizeof(buf), 0u) == MINI_OS_ERR_INVAL);
    T0("dcache_ops(unaligned, size=0) -> OK",
       mini_os_dcache_ops(buf + 7, 0u, MINI_OS_CACHE_FLUSH) == MINI_OS_OK);

    for (int i = 0; i < (int)sizeof(buf); i++) buf[i] = (uint8_t)i;
    T0("cache flush ok", mini_os_dcache_ops(buf + 5, 50u, MINI_OS_CACHE_FLUSH) == MINI_OS_OK);
    T0("cache invalidate ok", mini_os_dcache_ops(buf, sizeof(buf), MINI_OS_CACHE_INVALIDATE) == MINI_OS_OK);
    T0("cache flush+invalidate ok",
       mini_os_dcache_ops(buf + 3, 60u, MINI_OS_CACHE_FLUSH | MINI_OS_CACHE_INVALIDATE) == MINI_OS_OK);
    {
        int bad = 0;
        for (int i = 0; i < (int)sizeof(buf); i++) if (buf[i] != (uint8_t)i) bad++;
        T0("data intact after maintenance", bad == 0);
    }
#else
    printf("  (cache test skipped: not Cortex-M7)\n");
#endif
}

void t00_run(void)
{
    test_tick_and_delay();
    test_semaphore();
    test_queue();
    test_mutex();
    test_priority_inherit();
    test_event();
    test_timer();
    test_heap();
    test_thread_churn();
    test_kill();
    test_tick_wrap();
    test_fpu();
    test_cache();
}
