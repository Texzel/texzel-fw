/* Interface 4: the clock. The kernel's uptime is monotonic and counts from boot, which is what the core asks for. */
#include <zephyr/kernel.h>

#include "mf_zephyr.h"

static uint64_t mono_ms(void *ctx)
{
	ARG_UNUSED(ctx);
	return (uint64_t)k_uptime_get();
}

void mf_port_clock_init(mf_clock_t *c)
{
	c->ctx = NULL;
	c->mono_ms = mono_ms;
}
