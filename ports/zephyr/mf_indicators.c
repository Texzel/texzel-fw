/*
 * Interface 6 on a board: the button, one LED and a haptic motor where the board has one.
 *
 * Pins come from the board's `/zephyr,user` node (all optional):
 *
 *   button-gpios = <&gpio0 5 (GPIO_PULL_DOWN | GPIO_ACTIVE_HIGH)>;
 *   led-gpios    = <&gpio0 26 GPIO_ACTIVE_LOW>;
 *   haptic-gpios = <&gpio1 11 GPIO_ACTIVE_HIGH>;
 *
 * The motion sensor is in mf_motion_lsm6.c: `motion` is NULL on a board without the LSM6DS3TR-C node.
 */
#include <errno.h>

#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>

#include "mf_cue.h"
#include "mf_zephyr.h"

#define USER_NODE DT_PATH(zephyr_user)
#define HAS_BUTTON DT_NODE_HAS_PROP(USER_NODE, button_gpios)
#define HAS_LED DT_NODE_HAS_PROP(USER_NODE, led_gpios)
#define HAS_HAPTIC DT_NODE_HAS_PROP(USER_NODE, haptic_gpios)

#if HAS_BUTTON
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(USER_NODE, button_gpios);
static struct gpio_callback button_cb;

static void button_edge(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	mf_port_wake(MF_WAKE_BUTTON);
}
#endif
#if HAS_LED
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(USER_NODE, led_gpios);
#endif
#if HAS_HAPTIC
static const struct gpio_dt_spec haptic = GPIO_DT_SPEC_GET(USER_NODE, haptic_gpios);
#endif

/* A pulse or a cue is a list of on and off times in milliseconds (the first is "on"), played by a delayable work item per output so nothing here blocks the recorder.
 * The LED and the motor each have their own list: a pulse gives both the same, a cue (core/mf_cue.h) gives each the row of its own. The tone of a cue goes to the speaker
 * (mf_tone_i2s.c) on a board that has one. */
struct chan {
	struct k_work_delayable work;
	const uint16_t *ms;
	uint8_t n, step;
	void (*set)(bool on);
};

static struct k_spinlock lock;

static void led_set(bool on)
{
#if HAS_LED
	gpio_pin_set_dt(&led, on);
#endif
	ARG_UNUSED(on);
}

static void haptic_set(bool on)
{
#if HAS_HAPTIC
	gpio_pin_set_dt(&haptic, on);
#endif
	ARG_UNUSED(on);
}

static struct chan led_chan = {.set = led_set};
static struct chan haptic_chan = {.set = haptic_set};

static const uint16_t PULSE_SHORT[] = {80};
static const uint16_t PULSE_DOUBLE[] = {80, 80, 80};
static const uint16_t PULSE_LONG[] = {600};

static void step_fn(struct k_work *work)
{
	struct k_work_delayable *d = k_work_delayable_from_work(work);
	struct chan *c = CONTAINER_OF(d, struct chan, work);
	k_spinlock_key_t key = k_spin_lock(&lock);
	const uint16_t *ms = c->ms;
	uint8_t step = c->step;

	if (!ms || step >= c->n) {
		c->ms = NULL;
		k_spin_unlock(&lock, key);
		c->set(false);
		return;
	}
	c->step = step + 1;
	k_spin_unlock(&lock, key);
	c->set((step & 1) == 0);                    /* even steps are on, odd are the gaps */
	k_work_reschedule(&c->work, K_MSEC(ms[step]));
}

static void play(struct chan *c, const uint16_t *ms, uint8_t n)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	c->ms = n ? ms : NULL;
	c->n = n;
	c->step = 0;
	k_spin_unlock(&lock, key);
	k_work_reschedule(&c->work, K_NO_WAIT);     /* with nothing to play the first step turns the output off */
}

static void pulse(void *ctx, mf_pulse_t kind)
{
	ARG_UNUSED(ctx);
	switch (kind) {
	case MF_PULSE_SHORT:
		play(&led_chan, PULSE_SHORT, ARRAY_SIZE(PULSE_SHORT));
		play(&haptic_chan, PULSE_SHORT, ARRAY_SIZE(PULSE_SHORT));
		break;
	case MF_PULSE_DOUBLE:
		play(&led_chan, PULSE_DOUBLE, ARRAY_SIZE(PULSE_DOUBLE));
		play(&haptic_chan, PULSE_DOUBLE, ARRAY_SIZE(PULSE_DOUBLE));
		break;
	case MF_PULSE_LONG:
		play(&led_chan, PULSE_LONG, ARRAY_SIZE(PULSE_LONG));
		play(&haptic_chan, PULSE_LONG, ARRAY_SIZE(PULSE_LONG));
		break;
	default:
		break;
	}
}

static void cue(void *ctx, uint8_t kind)
{
	const mf_cue_def_t *d = mf_cue_def((mf_cue_t)kind);

	ARG_UNUSED(ctx);
	if (!d) {
		return;
	}
	play(&led_chan, d->led, d->nled);
	play(&haptic_chan, d->buzz, d->nbuzz);
	mf_port_tone_play((mf_cue_t)kind);
}

static bool button_down(void *ctx)
{
	ARG_UNUSED(ctx);
#if HAS_BUTTON
	return gpio_pin_get_dt(&button) > 0;
#else
	return false;
#endif
}

#if HAS_BUTTON && defined(CONFIG_POWEROFF)
#include <zephyr/sys/poweroff.h>

/* The last step of a power off (core/mf_poweroff.h). The button is read and the wake armed with interrupts locked, so it cannot change
 * between the two: a button that is down while a wake on a press is armed wakes the device again at once. */
int mf_port_power_off(void *ctx, bool wake_on_release)
{
	unsigned int key;

	ARG_UNUSED(ctx);
	key = irq_lock();
	if ((gpio_pin_get_dt(&button) > 0) != wake_on_release) {
		irq_unlock(key);
		return -EAGAIN;                     /* the caller waits again */
	}
	(void)gpio_pin_interrupt_configure_dt(&button, wake_on_release ? GPIO_INT_LEVEL_INACTIVE : GPIO_INT_LEVEL_ACTIVE);
#if DT_NODE_HAS_PROP(USER_NODE, antenna_enable_gpios)
	{
		static const struct gpio_dt_spec antenna = GPIO_DT_SPEC_GET(USER_NODE, antenna_enable_gpios);

		(void)gpio_pin_set_dt(&antenna, 0);     /* a pin that stays high costs power while the recorder is off */
	}
#endif
	sys_poweroff();                             /* does not return */
	irq_unlock(key);
	return -EIO;
}
#endif

void mf_port_indicators_init(mf_indicators_t *i)
{
	k_work_init_delayable(&led_chan.work, step_fn);
	k_work_init_delayable(&haptic_chan.work, step_fn);
#if HAS_BUTTON
	if (gpio_is_ready_dt(&button)) {
		(void)gpio_pin_configure_dt(&button, GPIO_INPUT);
		/* both edges wake the application loop: a press is seen at once, not at the next audio block */
		gpio_init_callback(&button_cb, button_edge, BIT(button.pin));
		if (gpio_add_callback(button.port, &button_cb) == 0) {
			(void)gpio_pin_interrupt_configure_dt(&button, GPIO_INT_EDGE_BOTH);
		}
	}
#endif
#if HAS_LED
	if (gpio_is_ready_dt(&led)) {
		(void)gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
	}
#endif
#if HAS_HAPTIC
	if (gpio_is_ready_dt(&haptic)) {
		(void)gpio_pin_configure_dt(&haptic, GPIO_OUTPUT_INACTIVE);
	}
#endif
	i->ctx = NULL;
	i->pulse = pulse;
	i->cue = cue;
	(void)mf_port_tone_init();                  /* a board with no speaker has the stub: the cue is the buzz and the LED only */
	i->button_down = button_down;
	i->motion = mf_port_motion_init() == 0 ? mf_port_motion_poll : NULL;     /* a board without the sensor has no motion */
}
