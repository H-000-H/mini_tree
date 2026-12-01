/* phase 04: diff_tests */
#include "fixtures.h"

void t04_run(void)
{
    /* S5 */
    {
        mini_os_thread_t *h;
        mini_os_thread_t *w;

        g_pi_mx      = mini_os_mutex_create("dlm");
        g_low_locked = 0;
        g_unlock_ret = -999;

        h = mini_os_thread_create("dh", 768U, 6U, del_holder, NULL);
        w = mini_os_thread_create("dw", 768U, 5U, del_waiter, NULL);
        (void)mini_os_thread_delay_ms(80U);
        CHECK("delete: holder locked", g_low_locked == 1);

        MT_LOG_INFO("st", "delete holder ret=%d", (int)mini_os_thread_delete(h));
        (void)mini_os_thread_delay_ms(120U);
        MT_LOG_INFO("st", "waiter lock ret after owner deleted = %d", g_unlock_ret);
        MT_LOG_INFO("st", "delete-with-lock: waiter ret=%d (0=handover, -8=timeout)",
                    g_unlock_ret);
        (void)mini_os_thread_delete(w);
    }

    /* S6 */
    {
        mini_os_thread_t *t = mini_os_thread_create("sp", 768U, 7U, susp_worker, NULL);
        int               a;
        int               b;

        (void)mini_os_thread_delay_ms(50U);
        CHECK("suspend ok", mini_os_thread_suspend(t) == 0);
        (void)mini_os_thread_delay_ms(30U);
        a = g_susp_cnt;
        (void)mini_os_thread_delay_ms(60U);
        b = g_susp_cnt;
        CHECK("suspended thread does not run", a == b);

        CHECK("resume ok", mini_os_thread_resume(t) == 0);
        (void)mini_os_thread_delay_ms(60U);
        CHECK("resumed thread runs again", g_susp_cnt > b);
        (void)mini_os_thread_delete(t);
    }

    /* S7 */
    absolute_delay_test();
}
