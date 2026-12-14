/* The wake up of the application loop: one event object, posted by the audio reader, the button interrupt and the Bluetooth callbacks. */
#include <zephyr/kernel.h>

#include "mf_zephyr.h"

K_EVENT_DEFINE(wake);

void mf_port_wake(uint32_t bits)
{
	k_event_post(&wake, bits);
}

uint32_t mf_port_wait(uint32_t timeout_ms)
{
	/* the safe variant clears what it returns atomically, so a bit posted while the loop runs is kept for the next wait */
	return k_event_wait_safe(&wake, MF_WAKE_ALL, false, timeout_ms == UINT32_MAX ? K_FOREVER : K_MSEC(timeout_ms));
}
