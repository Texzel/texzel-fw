/*
 * Interface 2 on a board: the microphone through Zephyr's DMIC API, 16 kHz mono 16 bit, one 20 ms frame (640 bytes) per block.
 *
 * The board names its microphone with the devicetree alias `dmic0`. A board that has none (the first ESP32 S3 spike) links this file
 * as a stub that reports no device, so the image still builds and says why it has no audio.
 *
 * A board whose microphone is powered through the PMIC says so in its `/zephyr,user` node (the Clip):
 *
 *   mic-supply = <&npm1300_ldo1>;                       the 1.8 V rail, switched on with the microphone and off with it
 *   pdm-enable-gpios = <&gpio1 14 GPIO_ACTIVE_HIGH>;    the level shifter on the PDM lines, high while the microphone runs
 *
 * The DMIC API knows nothing of either, so power(on) raises them first and waits for the rail and the microphone to settle, and the
 * first blocks after the start are dropped (a PDM microphone's output is not valid until it has run for a few milliseconds). Off
 * releases them in the other order. Each is enabled once per power(on) and disabled once per power(off), so the regulator's count stays
 * balanced.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/audio/dmic.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/regulator.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include "mf_gap.h"
#include "mf_safe.h"
#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_audio, LOG_LEVEL_INF);

#define FRAME_BYTES (MF_FRAME_SAMPLES * sizeof(int16_t))
#define BLOCKS 8                      /* 160 ms of audio queued in the driver before a frame is lost */

#if DT_NODE_EXISTS(DT_ALIAS(dmic0))

K_MEM_SLAB_DEFINE_STATIC(slab, FRAME_BYTES, BLOCKS, 4);

/* The DMA (or PDM) interrupt ends in the driver's queue. A small thread waits on that queue and wakes the application loop for each
 * block, so the loop itself sleeps between frames (mf_port_wait) and the CPU idles in tickless mode. The thread holds no audio: it moves
 * the block pointer to `ready`, which read_frame empties. */
K_MSGQ_DEFINE(ready, sizeof(void *), BLOCKS, sizeof(void *));
K_SEM_DEFINE(run_sem, 0, 1);
K_THREAD_STACK_DEFINE(reader_stack, CONFIG_MF_AUDIO_STACK_SIZE);
static struct k_thread reader_thread;
#define READ_TIMEOUT_MS 100           /* only bounds how long a stopped microphone is noticed; a running one returns every 20 ms */

#define USER_NODE DT_PATH(zephyr_user)
#define HAS_SUPPLY DT_NODE_HAS_PROP(USER_NODE, mic_supply)
#define HAS_SHIFTER DT_NODE_HAS_PROP(USER_NODE, pdm_enable_gpios)
#define SETTLE_MS 10                  /* the rail after it is enabled: the regulator waits its own startup delay, this is for the microphone */
#define DISCARD_FRAMES 5              /* 100 ms of the microphone starting up, dropped */

/* The gain of the PDM peripheral (a Nordic board only): `mic-gain = <0x3C>;` in the board's /zephyr,user node is the raw value of the peripheral's GAINL and
 * GAINR registers, 0x28 is 0 dB and a step is 0.5 dB (0x3C is +10 dB, as Omi runs the CV1; the range is 0 to 0x50). Without the property the chip default (0 dB)
 * stays. The Zephyr driver loads the default at dmic_configure, so it is written after that and again before each start. */
#if DT_NODE_HAS_COMPAT(DT_ALIAS(dmic0), nordic_nrf_pdm)
#include <hal/nrf_pdm.h>
#define HAS_NRF_PDM 1
#endif
#if DT_NODE_HAS_PROP(USER_NODE, mic_gain)
#if !defined(HAS_NRF_PDM)
#error "mic-gain is for the nRF PDM peripheral: this board's dmic0 is not one"
#endif
BUILD_ASSERT(DT_PROP(USER_NODE, mic_gain) <= 0x50, "mic-gain is 0 to 0x50 (0.5 dB steps, 0x28 is 0 dB)");
#define HAS_GAIN 1
#define MIC_GAIN DT_PROP(USER_NODE, mic_gain)
#endif

/* The microphone's own sleep (CONFIG_MF_MIC_SLEEP, core/mf_micsleep.h): the T5838's acoustic activity detect. Three pins of /zephyr,user:
 *
 *   mic-aad-wake-gpios   WAKE, microphone to chip, high while the sound is over the threshold
 *   mic-aad-thsel-gpios  THSEL, chip to microphone, the one wire line that writes its registers
 *   mic-aad-clk-gpios    PDMCLK, the pin of the PDM peripheral, taken over as a plain output to write the registers
 *
 * Its supply (the 1.8 V rail, pdm-enable-gpios) stays on while it sleeps: the registers and the detector live in it. The register write protocol
 * is the datasheet's (TDK DS-000383 v1.2, 5.3 to 5.5); the unlock sequence, the symbol widths and the way of parking the lines were taken from
 * Omi's t5838_aad.c (MIT, see NOTICE), which has run on this board. */
#ifdef CONFIG_MF_MIC_SLEEP
#if !(DT_NODE_HAS_PROP(USER_NODE, mic_aad_wake_gpios) && DT_NODE_HAS_PROP(USER_NODE, mic_aad_thsel_gpios) && DT_NODE_HAS_PROP(USER_NODE, mic_aad_clk_gpios))
#error "CONFIG_MF_MIC_SLEEP needs mic-aad-wake-gpios, mic-aad-thsel-gpios and mic-aad-clk-gpios in the board's /zephyr,user node"
#endif
#define HAS_AAD 1
#define AAD_REG_LPF 0x35              /* AAD A_LPF[2:0] */
#define AAD_REG_TH 0x36               /* AAD A_TH[3:0] */
#define AAD_REG_MODE 0x29             /* bit 3: AAD A enable */
#define AAD_LPF_2_0K 0x02             /* the corner Omi tuned on this board: 2.0 kHz */
#define AAD_ENABLE_A 0x08
#define AAD_DEVICE 0x53               /* written as 0x53 << 1 plus the write bit (0) */
#define AAD_PILOT 10                  /* CLK cycles of the start symbol: a zero is 1 pilot, a one is 3, a space 1, the stop 13 (more than 128 cycles) */
#define AAD_GUARD 60                  /* cycles of clock before the start and after the stop (the datasheet asks for 5) */
#define AAD_CLK_US 10                 /* the clock of the writes: 100 kHz, inside 50 kHz to 200 kHz */
#define AAD_ENTER_CLOCK_US 2500       /* more than 2 ms of clock in that range, then the clock stops and the microphone sleeps */
#define WAKE_MUTE_SAMPLES 160         /* 10 ms of the first block after a wake are zeroed: the microphone's wake up time is 6 ms (datasheet table 7) and the PDM filter needs a few more */
#endif

struct mic {
	const struct device *dev;
	volatile bool running;
	bool rail_on;
	int discard;
	mf_gap_t gap;                         /* the samples lost on the way; written by the reader thread only */
#ifdef HAS_AAD
	bool asleep;                          /* stopped on purpose, supply on, the wake pin armed */
	bool aad_unlocked;                    /* the five unlock writes were made since the supply came on (they last as long as it stays on) */
	bool aad_enabled;                     /* AAD A is enabled and its filter set */
	int aad_level;                        /* the threshold in the microphone, -1 when none was written */
	int mute;                             /* samples of the next block to zero (after a wake) */
#endif
};

static struct mic mic = {.dev = DEVICE_DT_GET(DT_ALIAS(dmic0))};

static void apply_gain(void)
{
#ifdef HAS_GAIN
	nrf_pdm_gain_set((NRF_PDM_Type *)DT_REG_ADDR(DT_ALIAS(dmic0)), MIC_GAIN, MIC_GAIN);
#endif
}

static int64_t now_us(void)
{
	return k_ticks_to_us_near64(k_uptime_ticks());
}

#if HAS_SUPPLY
static const struct device *const supply = DEVICE_DT_GET(DT_PHANDLE(USER_NODE, mic_supply));
#endif
#if HAS_SHIFTER
static const struct gpio_dt_spec shifter = GPIO_DT_SPEC_GET(USER_NODE, pdm_enable_gpios);
#endif
#ifdef HAS_AAD
static const struct gpio_dt_spec aad_wake = GPIO_DT_SPEC_GET(USER_NODE, mic_aad_wake_gpios);
static const struct gpio_dt_spec aad_thsel = GPIO_DT_SPEC_GET(USER_NODE, mic_aad_thsel_gpios);
static const struct gpio_dt_spec aad_clk = GPIO_DT_SPEC_GET(USER_NODE, mic_aad_clk_gpios);
static struct gpio_callback aad_wake_cb;
static atomic_t aad_edge;                 /* the wake pin rose since the microphone went to sleep */
#endif

static int rail(struct mic *m, bool on)
{
	if (m->rail_on == on) {
		return 0;
	}
#if HAS_SHIFTER
	if (on && gpio_is_ready_dt(&shifter)) {
		(void)gpio_pin_configure_dt(&shifter, GPIO_OUTPUT_ACTIVE);
	}
#endif
#ifdef HAS_AAD
	if (!on) {
		/* Release the parked lines before the 1.8 V goes: 3 V pins must not back power the unpowered level shifter. The registers
		 * of the microphone go with its supply, so the next sleep writes them all again. */
		(void)gpio_pin_configure_dt(&aad_thsel, GPIO_DISCONNECTED);
		(void)gpio_pin_configure_dt(&aad_clk, GPIO_DISCONNECTED);
		m->aad_unlocked = m->aad_enabled = false;
		m->aad_level = -1;
	}
#endif
#if HAS_SUPPLY
	int rc;

	if (!device_is_ready(supply)) {
		return -ENODEV;
	}
	rc = on ? regulator_enable(supply) : regulator_disable(supply);
	if (rc != 0) {
		return rc;
	}
#endif
	if (on) {
		k_sleep(K_MSEC(SETTLE_MS));
#ifdef HAS_AAD
		(void)gpio_pin_configure_dt(&aad_thsel, GPIO_OUTPUT_INACTIVE);      /* THSEL low while the microphone runs */
#endif
	}
#if HAS_SHIFTER
	if (!on && gpio_is_ready_dt(&shifter)) {
		(void)gpio_pin_set_dt(&shifter, 0);
	}
#endif
	m->rail_on = on;
	return 0;
}

#ifdef HAS_AAD
static int wake_up(struct mic *m);
#endif

static int start(struct mic *m)
{
	int rc;

	if (m->running) {
		return 0;
	}
#ifdef HAS_AAD
	if (m->asleep) {
		return wake_up(m);
	}
	m->mute = 0;
#endif
	rc = rail(m, true);
	if (rc != 0) {
		return rc;
	}
	void *stale;

	while (k_msgq_get(&ready, &stale, K_NO_WAIT) == 0) {           /* a block the reader queued while the microphone was stopping */
		k_mem_slab_free(&slab, stale);
	}
	mf_gap_restart(&m->gap);                                       /* the time the microphone was off is not a gap */
	apply_gain();
	rc = dmic_trigger(m->dev, DMIC_TRIGGER_START);
	if (rc == 0) {
		m->running = true;
		m->discard = DISCARD_FRAMES;
		mf_port_wd_audio_expect(true);                         /* the supervisor now expects the reader to check in (core/mf_watchdog.h) */
		k_sem_give(&run_sem);
	} else {
		(void)rail(m, false);
	}
	return rc;
}

/* The microphone stops and its supply stays on. */
static int halt(struct mic *m)
{
	void *block;
	int rc = dmic_trigger(m->dev, DMIC_TRIGGER_STOP);

	if (rc == 0) {
		m->running = false;
		mf_port_wd_audio_expect(false);
		mf_gap_stop(&m->gap, now_us());                         /* blocks that were due and never came */
		while (k_msgq_get(&ready, &block, K_NO_WAIT) == 0) {       /* what the loop never collected */
			k_mem_slab_free(&slab, block);
		}
	}
	return rc;
}

#ifdef HAS_AAD
/* ---------------------------------------------------------------- the microphone's sleep (T5838, AAD A) */

static void aad_wake_isr(const struct device *port, struct gpio_callback *cb, uint32_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	atomic_set(&aad_edge, 1);
	mf_port_wake(MF_WAKE_AUDIO);                                    /* the application loop looks at the wake pin */
}

/* `cycles` periods of the clock on PDMCLK, with the interrupts off so that one symbol is not stretched. */
static void clock_run(unsigned int cycles)
{
	unsigned int key = irq_lock();

	for (unsigned int i = 0; i < cycles; i++) {
		gpio_pin_set_dt(&aad_clk, 1);
		k_busy_wait(AAD_CLK_US / 2);
		gpio_pin_set_dt(&aad_clk, 0);
		k_busy_wait(AAD_CLK_US / 2);
	}
	irq_unlock(key);
}

static void symbol(unsigned int pilots)
{
	gpio_pin_set_dt(&aad_thsel, 1);
	clock_run(pilots * AAD_PILOT);
	gpio_pin_set_dt(&aad_thsel, 0);
	clock_run(AAD_PILOT);                                           /* the space */
}

/* One register write: guard clocks, start (the pilot), 24 bits, stop, guard clocks (datasheet 5.3). */
static void aad_write(uint8_t reg, uint8_t data)
{
	const uint8_t bytes[3] = {AAD_DEVICE << 1, reg, data};

	k_sched_lock();
	gpio_pin_set_dt(&aad_thsel, 0);
	clock_run(AAD_GUARD);
	symbol(1);
	for (unsigned int b = 0; b < 3; b++) {
		for (int bit = 7; bit >= 0; bit--) {
			symbol((bytes[b] >> bit) & 1u ? 3u : 1u);
		}
	}
	gpio_pin_set_dt(&aad_thsel, 1);
	clock_run(AAD_PILOT * 13u);                                     /* the stop symbol: more than 128 cycles */
	gpio_pin_set_dt(&aad_thsel, 0);
	clock_run(AAD_GUARD);
	k_sched_unlock();
	k_yield();
}

static void pdm_off(void)
{
#ifdef HAS_NRF_PDM
	nrf_pdm_disable((NRF_PDM_Type *)DT_REG_ADDR(DT_ALIAS(dmic0)));   /* stopping the stream does not free PDMCLK for the pin writes */
#endif
}

/* Everything the sleep needs of the microphone, written once and kept while the supply stays on: the unlock, the filter, the enable. Only a
 * new threshold is a write each time. */
static int aad_program(struct mic *m, uint8_t level)
{
	static const uint8_t unlock[5][2] = {{0x5C, 0x00}, {0x3E, 0x00}, {0x6F, 0x00}, {0x3B, 0x00}, {0x4C, 0x00}};

	if (!gpio_is_ready_dt(&aad_clk) || !gpio_is_ready_dt(&aad_thsel) || !gpio_is_ready_dt(&aad_wake)) {
		return -ENODEV;
	}
	if (gpio_pin_configure_dt(&aad_clk, GPIO_OUTPUT_INACTIVE) != 0 || gpio_pin_configure_dt(&aad_thsel, GPIO_OUTPUT_INACTIVE) != 0) {
		return -EIO;
	}
	if (!m->aad_unlocked) {
		for (unsigned int i = 0; i < ARRAY_SIZE(unlock); i++) {
			aad_write(unlock[i][0], unlock[i][1]);
		}
		m->aad_unlocked = true;
	}
	if (m->aad_level < 0) {
		aad_write(AAD_REG_LPF, AAD_LPF_2_0K);
	}
	if (m->aad_level != (int)level) {
		aad_write(AAD_REG_TH, level);
		m->aad_level = level;
	}
	if (!m->aad_enabled) {
		aad_write(AAD_REG_MODE, AAD_ENABLE_A);                     /* the microphone answers with a 12 us pulse on WAKE: the interrupt is not armed yet */
		m->aad_enabled = true;
	}
	k_sched_lock();
	clock_run(AAD_ENTER_CLOCK_US / AAD_CLK_US);                       /* then the clock stops, and the microphone is in AAD A */
	k_sched_unlock();
	/* Parked high, as Omi found: low, PDMCLK and THSEL fight the level shifter's pull ups (about 0.5 mA each). A clock with no edges keeps it asleep. */
	gpio_pin_set_dt(&aad_clk, 1);
	gpio_pin_set_dt(&aad_thsel, 1);
	return 0;
}

static void aad_disarm(void)
{
	(void)gpio_pin_interrupt_configure_dt(&aad_wake, GPIO_INT_DISABLE);
	(void)gpio_pin_set_dt(&aad_thsel, 0);
	(void)gpio_pin_configure_dt(&aad_clk, GPIO_INPUT);                 /* PDMCLK goes back to the PDM peripheral at the next start */
}

/* The microphone runs again. The supply never went off, so there is no settle time and no 100 ms of dropped blocks: the first block has its first
 * 10 ms zeroed (WAKE_MUTE_SAMPLES) and the rest is audio. */
static int wake_up(struct mic *m)
{
	void *stale;
	int rc;

	if (m->running) {
		return 0;
	}
	aad_disarm();
	m->asleep = false;
	while (k_msgq_get(&ready, &stale, K_NO_WAIT) == 0) {
		k_mem_slab_free(&slab, stale);
	}
	mf_gap_restart(&m->gap);                                       /* the time asleep is not a gap */
	mf_port_wd_audio_expect(true);                                 /* from now the supervisor expects the reader: a restart that fails is caught by it */
	m->discard = 0;
	m->mute = WAKE_MUTE_SAMPLES;
	apply_gain();
	rc = dmic_trigger(m->dev, DMIC_TRIGGER_START);
	if (rc == 0) {
		m->running = true;
		k_sem_give(&run_sem);
	}
	return rc;
}

static int sleep_enter(void *ctx, uint8_t level)
{
	struct mic *m = ctx;
	int rc;

	if (m->asleep) {
		return 0;
	}
	if (!m->running || !m->rail_on) {
		return -EINVAL;
	}
	if (level > 15) {
		level = 15;
	}
	rc = halt(m);
	if (rc != 0) {
		return rc;                                                  /* it still runs */
	}
	pdm_off();
	rc = aad_program(m, level);
	if (rc != 0) {
		m->aad_unlocked = m->aad_enabled = false;                   /* unknown state: write it all again next time */
		m->aad_level = -1;
		(void)wake_up(m);                                           /* never leave it deaf; if this fails too, sleep_exit tries again */
		return rc;
	}
	atomic_clear(&aad_edge);
	m->asleep = true;
	(void)gpio_pin_interrupt_configure_dt(&aad_wake, GPIO_INT_EDGE_RISING);
	return 0;
}

static int sleep_exit(void *ctx)
{
	return wake_up(ctx);
}

static int sleep_wake(void *ctx)
{
	struct mic *m = ctx;
	int bits;

	if (!m->asleep) {
		return -ENODEV;
	}
	bits = atomic_cas(&aad_edge, 1, 0) ? 1 : 0;
	if (gpio_pin_get_dt(&aad_wake) > 0) {
		bits |= 2;
	}
	return bits;
}
#endif /* HAS_AAD */

static int stop(struct mic *m)
{
	int rc;

#ifdef HAS_AAD
	if (m->asleep) {                                                /* shutting down while asleep: the clock is already off, the supply goes now */
		aad_disarm();
		m->asleep = false;
		mf_port_wd_audio_expect(false);
		return rail(m, false);
	}
#endif
	if (!m->running) {
		return 0;
	}
	rc = halt(m);
	if (rc == 0) {
		(void)rail(m, false);
	}
	return rc;
}

static void reader(void *a, void *b, void *c)
{
	struct mic *m = a;

	ARG_UNUSED(b);
	ARG_UNUSED(c);
	for (;;) {
		k_sem_take(&run_sem, K_FOREVER);
		while (m->running) {
			void *block;
			size_t size;
			int rc = dmic_read(m->dev, 0, &block, &size, READ_TIMEOUT_MS);

			mf_port_wd_audio_alive();                        /* every pass, with a block, a timeout or an error: only a driver that never returns is a hang */
			if (rc == 0) {
				if (!m->running) {
					k_mem_slab_free(&slab, block);     /* stopped meanwhile */
					continue;
				}
				mf_gap_block(&m->gap, now_us());             /* stamped as soon as the driver hands the block over */
				if (size < FRAME_BYTES || k_msgq_put(&ready, &block, K_NO_WAIT) != 0) {
					mf_gap_dropped(&m->gap, MF_FRAME_SAMPLES);
					k_mem_slab_free(&slab, block);     /* a short block, or the loop is far behind */
				} else {
					mf_port_wake(MF_WAKE_AUDIO);
				}
			} else if (rc != -EAGAIN && rc != -ETIMEDOUT) {
				k_sleep(K_MSEC(20));                        /* a driver error: do not spin */
			}
		}
	}
}

static int read_frame(void *ctx, int16_t *pcm)
{
	struct mic *m = ctx;
	void *block;

	if (!m->running || k_msgq_get(&ready, &block, K_NO_WAIT) != 0) {
		return 0;
	}
	memcpy(pcm, block, FRAME_BYTES);
	k_mem_slab_free(&slab, block);
	if (m->discard > 0) {                  /* the microphone is still starting up */
		m->discard--;
		return 0;
	}
#ifdef HAS_AAD
	if (m->mute > 0) {                     /* the first block after a wake: its start is the microphone waking up */
		memset(pcm, 0, (size_t)MIN(m->mute, (int)MF_FRAME_SAMPLES) * sizeof(int16_t));
		m->mute = 0;
	}
#endif
	return 1;
}

static int power(void *ctx, bool on)
{
	return on ? start(ctx) : stop(ctx);
}

static void gaps(void *ctx, mf_audio_gaps_t *out)
{
	struct mic *m = ctx;

	mf_gap_get(&m->gap, out);
}

int mf_port_audio_init(mf_audio_t *a)
{
	struct pcm_stream_cfg stream = {
		.pcm_rate = 16000,
		.pcm_width = 16,
		.block_size = FRAME_BYTES,
		.mem_slab = &slab,
	};
	struct dmic_cfg cfg = {
		.io = {
			.min_pdm_clk_freq = 1000000,
			.max_pdm_clk_freq = 3500000,
			.min_pdm_clk_dc = 40,
			.max_pdm_clk_dc = 60,
		},
		.streams = &stream,
		.channel = {
			.req_num_streams = 1,
			.req_num_chan = 1,
		},
	};
	int rc;

	if (!device_is_ready(mic.dev)) {
		return -ENODEV;
	}
	cfg.channel.req_chan_map_lo = dmic_build_channel_map(0, 0, PDM_CHAN_LEFT);
	rc = dmic_configure(mic.dev, &cfg);
	if (rc != 0) {
		LOG_ERR("dmic_configure failed: %d", rc);
		return rc;
	}
	apply_gain();
	a->ctx = &mic;
	a->read_frame = read_frame;
	a->power = power;
	a->gaps = gaps;
	a->sleep_enter = NULL;
	a->sleep_exit = NULL;
	a->sleep_wake = NULL;
#ifdef HAS_AAD
	mic.aad_level = -1;
	if (gpio_is_ready_dt(&aad_wake) && gpio_pin_configure_dt(&aad_wake, GPIO_INPUT) == 0) {
		gpio_init_callback(&aad_wake_cb, aad_wake_isr, BIT(aad_wake.pin));
		if (gpio_add_callback(aad_wake.port, &aad_wake_cb) == 0) {
			a->sleep_enter = sleep_enter;
			a->sleep_exit = sleep_exit;
			a->sleep_wake = sleep_wake;
		}
	}
	if (a->sleep_enter == NULL) {
		LOG_WRN("the microphone's wake pin is not usable: it will not sleep");
	}
#endif
	mf_gap_init(&mic.gap);
	k_thread_create(&reader_thread, reader_stack, K_THREAD_STACK_SIZEOF(reader_stack), reader, &mic, NULL, NULL,
			CONFIG_MF_THREAD_PRIORITY - 1, 0, K_NO_WAIT);
	k_thread_name_set(&reader_thread, "mf_mic");
	mf_port_task_set(MF_TASK_AUDIO, &reader_thread);      /* a fault is named for the thread that ran it (core/mf_safe.h) */
	return 0;
}

#else /* no microphone on this board */

static int no_frame(void *ctx, int16_t *pcm)
{
	ARG_UNUSED(ctx);
	ARG_UNUSED(pcm);
	return 0;
}

/* The image still starts (card, Bluetooth, the relay session) and records nothing: the finding is in boards/xiao_esp32s3/README.md. */
int mf_port_audio_init(mf_audio_t *a)
{
	LOG_WRN("this board has no dmic0 alias: no audio");
	a->ctx = NULL;
	a->read_frame = no_frame;
	a->power = NULL;
	a->gaps = NULL;
	a->sleep_enter = NULL;
	a->sleep_exit = NULL;
	a->sleep_wake = NULL;
	return 0;
}

#endif
