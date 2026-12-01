/* Minimal board layer for QEMU mps2-an385: vectors, reset, CMSDK UART console.
 * Only what the kernel tests need; no vendor SDK. */

#include <stdint.h>
#include <stdio.h>

#include "schedule.h"

void pendsv_handler(void);
void svc_handler(void);

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

/* CMSDK APB UART0 on AN385 */
#define UART_DATA  (*(volatile uint32_t *)0x40004000u)
#define UART_STATE (*(volatile uint32_t *)0x40004004u)
#define UART_CTRL  (*(volatile uint32_t *)0x40004008u)
#define UART_BAUD  (*(volatile uint32_t *)0x40004010u)   /* BAUDDIV: 0x0C is INTSTATUS */
#define UART_TXBF  (1u << 0)

void qemu_uart_init(void)
{
    UART_BAUD = 16u;
    UART_CTRL = 3u;
}

void qemu_putc(char c)
{
    /* bounded wait: never spin forever if the state bit reads oddly */
    for (volatile int i = 0; i < 2000; i++)
    {
        if ((UART_STATE & UART_TXBF) == 0u)
            break;
    }
    UART_DATA = (uint32_t)(uint8_t)c;
}

void qemu_puts(const char *m);

static void raw_str(const char *m)
{
    while (*m) qemu_putc(*m++);
}

/* Cortex-M7: CP10/CP11 full access + I/D cache on */
void board_cpu_setup(void)
{
    *(volatile uint32_t *)0xE000ED88u |= (0xFu << 20);   /* CPACR: cp10/cp11 full */
    __asm volatile("dsb\n isb" ::: "memory");
    *(volatile uint32_t *)0xE000ED14u &= ~(1u << 3);            /* CCR.UNALIGN_TRP off */
    *(volatile uint32_t *)0xE000ED14u |= (1u << 16) | (1u << 17); /* CCR: IC, DC */
    __asm volatile("dsb\n isb" ::: "memory");
}

uint32_t board_ccr(void)
{
    return *(volatile uint32_t *)0xE000ED14u;
}

uint32_t board_cpacr(void)
{
    return *(volatile uint32_t *)0xE000ED88u;
}

/* newlib syscall glue: printf -> UART */
int _write(int fd, const char *buf, int len)
{
    (void)fd;
    for (int i = 0; i < len; i++)
    {
        if (buf[i] == '\n')
            qemu_putc('\r');
        qemu_putc(buf[i]);
    }
    return len;
}

/* newlib malloc must NOT share the kernel heap region: give it its own arena */
static uint8_t s_sbrk_arena[8192] __attribute__((aligned(8)));
static size_t  s_sbrk_used;

void *_sbrk(ptrdiff_t incr)
{
    if (incr < 0 || (size_t)incr > sizeof(s_sbrk_arena) - s_sbrk_used)
        return (void *)-1;
    void *p = &s_sbrk_arena[s_sbrk_used];
    s_sbrk_used += (size_t)incr;
    return p;
}

int _read(int fd, char *buf, int len) { (void)fd; (void)buf; (void)len; return -1; }
int _close(int fd) { (void)fd; return -1; }
int _lseek(int fd, int off, int whence) { (void)fd; (void)off; (void)whence; return -1; }
int _fstat(int fd, void *st) { (void)fd; (void)st; return 0; }
int _isatty(int fd) { (void)fd; return 1; }
int _getpid(void) { return 1; }
int _kill(int pid, int sig) { (void)pid; (void)sig; return -1; }

__attribute__((noreturn)) void fault_loop(void)
{
    for (;;)
    {
    }
}

void qemu_puts(const char *m) { raw_str(m); }

static void raw_hex(uint32_t v)
{
    static const char d[] = "0123456789abcdef";
    raw_str("0x");
    for (int i = 28; i >= 0; i -= 4) qemu_putc(d[(v >> i) & 0xF]);
}

void Fault_Handler(void)
{
    /* the frame sits on MSP (handler) or PSP (thread); print both */
    uint32_t  msp_v;
    uint32_t  psp_v;
    __asm volatile("mrs %0, msp" : "=r"(msp_v));
    __asm volatile("mrs %0, psp" : "=r"(psp_v));
    raw_str("\r\n[FAULT] msp_pc=");
    raw_hex(((uint32_t *)msp_v)[6]);
    raw_str(" psp_pc=");
    raw_hex(((uint32_t *)psp_v)[6]);
    raw_str(" lr=");
    raw_hex(((uint32_t *)psp_v)[5]);
    raw_str(" xpsr=");
    raw_hex(((uint32_t *)psp_v)[7]);
    raw_str(" sp=");
    raw_hex(psp_v);
    raw_str(" cfsr=");
    raw_hex(*(volatile uint32_t *)0xE000ED28u);
    raw_str(" hfsr=");
    raw_hex(*(volatile uint32_t *)0xE000ED2Cu);
    raw_str(" mmar=");
    raw_hex(*(volatile uint32_t *)0xE000ED34u);
    raw_str("\r\n");
    fault_loop();
}

/* vector directly at the kernel entries: a C wrapper would clobber LR
 * (EXC_RETURN), which the PendSV/SVC code needs to pick the stack */

extern int main(void);
extern void __libc_init_array(void);   /* crt0 is not linked: run .init_array ourselves */


void _init(void) {}
void _fini(void) {}

void Reset_Handler(void)
{
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;

    qemu_uart_init();
    while (dst < &_edata)
        *dst++ = *src++;
    for (dst = &_sbss; dst < &_ebss; dst++)
        *dst = 0u;

    board_cpu_setup();
    __libc_init_array();

    (void)main();
    fault_loop();
}

extern uint32_t _estack;

__attribute__((section(".isr_vector"), used))
void (*const g_vectors[])(void) = {
    (void (*)(void)) & _estack,
    Reset_Handler,
    Fault_Handler, /* NMI */
    Fault_Handler, /* HardFault */
    Fault_Handler, /* MemManage */
    Fault_Handler, /* BusFault */
    Fault_Handler, /* UsageFault */
    0, 0, 0, 0,
    (void (*)(void))svc_handler, /* 11 */
    Fault_Handler,               /* DebugMon */
    0,
    (void (*)(void))pendsv_handler,          /* 14 */
    (void (*)(void))mini_os_systick_handler, /* 15 */
};
