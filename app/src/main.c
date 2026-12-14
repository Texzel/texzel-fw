/* The image's entry point: start the device and run it. Everything else is in mf_app.c and core/. */
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "mf_app.h"
#include "mf_safe.h"
#include "mf_watchdog.h"
#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_main, LOG_LEVEL_INF);

/* The loop sleeps until audio, the button or the relay link wakes it, or a deadline comes (mf_app_run): no polling, so tickless idle
 * lets the CPU sleep between frames. */
static void run(void *a, void *b, void *c)
{
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	mf_app_run(a);
}

K_THREAD_STACK_DEFINE(stack, CONFIG_MF_STACK_SIZE);
static struct k_thread thread;

#ifdef CONFIG_MF_WATCHDOG
/* The supervisor of the hardware watchdog: a thread of its own, above the recorder's priority, so that a recorder that spins is seen too. It does nothing but look. */
static void supervise(void *a, void *b, void *c)
{
	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		mf_app_supervise(a);
		k_msleep(MF_WD_PERIOD_MS);
	}
}

K_THREAD_STACK_DEFINE(wd_stack, CONFIG_MF_WDT_STACK_SIZE);
static struct k_thread wd_thread;
#endif

int main(void)
{
	mf_app_t *app = mf_app_get();
	int rc = mf_app_init(app, mf_app_model());

	if (rc != 0) {
		LOG_ERR("start up failed: %d", rc);
		return rc;
	}
	/* Opus and the recorder run on a thread of their own, sized for the encoder, not on the main thread. */
	k_thread_create(&thread, stack, K_THREAD_STACK_SIZEOF(stack), run, app, NULL, NULL, CONFIG_MF_THREAD_PRIORITY, 0, K_NO_WAIT);
	k_thread_name_set(&thread, "mf");
	mf_port_task_set(MF_TASK_APP, &thread);               /* a fault is named for the thread that ran it (core/mf_safe.h) */
#ifdef CONFIG_MF_WATCHDOG
	k_thread_create(&wd_thread, wd_stack, K_THREAD_STACK_SIZEOF(wd_stack), supervise, app, NULL, NULL, CONFIG_MF_THREAD_PRIORITY - 2, 0, K_NO_WAIT);
	k_thread_name_set(&wd_thread, "mf_wd");
	mf_port_task_set(MF_TASK_SUPERVISOR, &wd_thread);
#endif
	return 0;
}
