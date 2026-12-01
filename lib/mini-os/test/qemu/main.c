/* Runner: boot the kernel, then run every phase in order and print a summary. */

#include "tst.h"

void t00_run(void);
void t01_run(void);
void t02_run(void);
void t03_run(void);
void t04_run(void);
void t05_run(void);
void t06_run(void);
void t07_run(void);
void t08_run(void);
void t09_run(void);
void t10_run(void);
void t11_run(void);
void t12_run(void);
void t13_run(void);

int g_pass;
int g_fail;

/* phase selection: TEST_PHASES is "00,05,11" or empty for all */
#ifndef TEST_PHASES
#define TEST_PHASES ""
#endif

static int want(unsigned idx)
{
    char        code[3];
    const char *sel = TEST_PHASES;
    char        buf[256];
    const char *p;
    size_t      n = 0;

    if (sel[0] == '\0')
        return 1;                       /* empty = run everything */

    code[0] = (char)('0' + idx / 10u);
    code[1] = (char)('0' + idx % 10u);
    code[2] = '\0';

    while (*sel && n < sizeof(buf) - 1)
        buf[n++] = *sel++;
    buf[n] = '\0';

    for (p = buf; (p = strstr(p, code)) != NULL; p += 2)
    {
        if ((p == buf || p[-1] == ',') && (p[2] == '\0' || p[2] == ','))
            return 1;
    }
    return 0;
}

static const char *const k_names[14] = {
    "basics/Fpu/cache", "functional", "boundary", "mini-os specific",
    "vs FreeRTOS", "stress", "lifecycle", "uncovered",
    "isr/static/kill", "timeslice/edf/pool", "api boundary", "abuse",
    "remaining", "deadline/wrap",
};

#define RUN(idx, fn)                                                  \
    do {                                                              \
        if (want(idx)) {                                              \
            printf("\n== phase %02u: %s\n", idx, k_names[idx]);       \
            fn();                                                     \
        } else {                                                      \
            printf("-- phase %02u skipped (%s)\n", idx, k_names[idx]); \
        }                                                             \
    } while (0)

static void runner(void *param)
{
    (void)param;

    printf("\n=== mini-os kernel test suite (QEMU mps2-an500, Cortex-M7) ===\n");

    printf("phases: %s\n", TEST_PHASES[0] ? TEST_PHASES : "all");

    RUN(0,  t00_run);
    RUN(1,  t01_run);
    RUN(2,  t02_run);
    RUN(3,  t03_run);
    RUN(4,  t04_run);
    RUN(5,  t05_run);
    RUN(6,  t06_run);
    RUN(7,  t07_run);
    RUN(8,  t08_run);
    RUN(9,  t09_run);
    RUN(10, t10_run);
    RUN(11, t11_run);
    RUN(12, t12_run);
    RUN(13, t13_run);

    printf("\nRESULT: %d pass, %d fail\n", g_pass, g_fail);
    /* Exit QEMU cleanly via ARM semihosting SYS_EXIT (0x18, ADP_Stopped_ApplicationExit). */
    {
        register uint32_t r0 __asm("r0") = 0x18u;
        register uint32_t r1 __asm("r1") = (g_fail == 0) ? 0x20026u : 1u;
        __asm volatile("bkpt #0xab" : : "r"(r0), "r"(r1) : "memory");
    }
    for (;;)
        (void)mini_os_thread_delay_ms(1000U);
}

int main(void)
{
    (void)mini_os_schedule_init();
    mini_os_thread_idle_create();
    (void)mini_os_thread_create("runner", 3072U, 4U, runner, NULL);
    (void)mini_os_systick_init(0U);
    (void)mini_os_schedule_start();
    return 0;
}
