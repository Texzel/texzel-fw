/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * DMIC API on top of a raw sample source. See dmic_esp32_i2s_core.h.
 */
#include <errno.h>
#include <string.h>

#include <zephyr/logging/log.h>
#include <zephyr/pm/policy.h>

#include "dmic_esp32_i2s_core.h"

LOG_MODULE_REGISTER(dmic_esp32_i2s, CONFIG_AUDIO_DMIC_LOG_LEVEL);

#define PCM_BYTES 2u         /* the blocks the application gets are 16 bit PCM */

void esp32_dmic_init(struct esp32_dmic *d, const struct esp32_dmic_params *params, const struct esp32_dmic_backend *backend,
		     void **queue_storage, uint32_t queue_len)
{
	d->params = params;
	d->backend = backend;
	d->queue_storage = queue_storage;
	d->queue_len = queue_len;
	k_msgq_init(&d->queue, (char *)queue_storage, sizeof(void *), queue_len);
}

static void flush(struct esp32_dmic *d)
{
	void *block;

	while (k_msgq_get(&d->queue, &block, K_NO_WAIT) == 0) {
		k_mem_slab_free(d->slab, block);
	}
}

static int configure(const struct device *dev, struct dmic_cfg *cfg)
{
	struct esp32_dmic *d = dev->data;
	const struct esp32_dmic_params *p = d->params;
	const struct pcm_stream_cfg *stream;
	struct esp32_i2s_hw_cfg hw;
	struct esp32_i2s_hw_plan plan;
	uint32_t channels, frames;
	int rc;

	if (d->running) {
		return -EBUSY;
	}
	if (cfg == NULL || cfg->streams == NULL || cfg->channel.req_num_streams != 1) {
		return -EINVAL;                 /* one stream: the receiver has one DMA channel */
	}
	stream = &cfg->streams[0];
	channels = cfg->channel.req_num_chan;
	if (stream->pcm_width != 16 || (channels != 1 && channels != 2) || stream->mem_slab == NULL || stream->pcm_rate == 0) {
		return -EINVAL;
	}
	if (stream->block_size == 0 || stream->block_size % (PCM_BYTES * channels) != 0 || stream->block_size > stream->mem_slab->info.block_size) {
		return -EINVAL;
	}
	frames = stream->block_size / (PCM_BYTES * channels);

	memset(&hw, 0, sizeof(hw));
	hw.mode = p->mode;
	hw.sample_rate_hz = stream->pcm_rate;
	hw.data_bits = p->data_bits;
	hw.slot_bits = p->slot_bits;
	hw.stereo = channels == 2;
	hw.right = p->right;                    /* a board's microphone is wired to one slot: that is devicetree's to say, not the caller's */
	hw.pdm_dsr_16 = p->pdm_dsr_16;
	hw.format = p->format;
	hw.mclk_multiple = 256;
	hw.clk_src = p->clk_src;
	hw.src_clk_hz = p->src_clk_hz;
	hw.dma_frames = frames;
	rc = esp32_i2s_hw_plan(&hw, &plan);
	if (rc != 0) {
		LOG_ERR("%u Hz does not fit the clock: %d", (unsigned int)stream->pcm_rate, rc);
		return rc;
	}
	if (plan.dma_bytes != frames * plan.bytes_per_sample * plan.active_slots) {
		LOG_ERR("a block of %u bytes is more than one DMA buffer (%u bytes at most)", stream->block_size, ESP32_I2S_DMA_BUF_MAX);
		return -EINVAL;
	}
	if (p->mode == ESP32_I2S_HW_PDM_RX && cfg->io.max_pdm_clk_freq != 0) {
		uint32_t pdm_hz = esp32_i2s_pdm_clk_hz(stream->pcm_rate, p->pdm_dsr_16);

		if (pdm_hz < cfg->io.min_pdm_clk_freq || pdm_hz > cfg->io.max_pdm_clk_freq) {
			LOG_ERR("the PDM clock would be %u Hz, the microphone takes %u to %u", (unsigned int)pdm_hz,
				(unsigned int)cfg->io.min_pdm_clk_freq, (unsigned int)cfg->io.max_pdm_clk_freq);
			return -EINVAL;
		}
	}
	rc = d->backend->prepare(dev, &hw, &plan);
	if (rc != 0) {
		return rc;
	}
	flush(d);
	d->cfg = hw;
	d->plan = plan;
	d->slab = stream->mem_slab;
	d->block_size = stream->block_size;
	d->configured = true;
	cfg->channel.act_chan_map_lo = dmic_build_channel_map(0, 0, p->right ? PDM_CHAN_RIGHT : PDM_CHAN_LEFT);
	cfg->channel.act_num_chan = channels;
	cfg->channel.act_num_streams = 1;
	return 0;
}

/* The power lock around the DMA run, ESP-IDF's esp_pm_lock for the APB clock: light sleep (PM state standby, the S3's `light_sleep`)
 * stops the clocks the receiver and its DMA channel run on, so it must not start while a run is going. Taken before the backend starts the
 * first buffer, given back after it stopped; counted by pm_policy_state_lock_get(), so other holders (the radio) do not disturb it. With
 * CONFIG_PM off the calls do nothing, and `pm_locked` still says what the driver holds, for the tests. */
static void pm_lock(struct esp32_dmic *d)
{
	if (!d->pm_locked) {
		pm_policy_state_lock_get(PM_STATE_STANDBY, PM_ALL_SUBSTATES);
		d->pm_locked = true;
	}
}

static void pm_unlock(struct esp32_dmic *d)
{
	if (d->pm_locked) {
		pm_policy_state_lock_put(PM_STATE_STANDBY, PM_ALL_SUBSTATES);
		d->pm_locked = false;
	}
}

static int trigger(const struct device *dev, enum dmic_trigger cmd)
{
	struct esp32_dmic *d = dev->data;
	int rc;

	if (!d->configured) {
		return -EIO;
	}
	switch (cmd) {
	case DMIC_TRIGGER_START:
		if (d->running) {
			return 0;
		}
		d->dropped = 0;
		d->delivered = 0;
		d->running = true;             /* the first buffer may finish before start() returns */
		pm_lock(d);
		rc = d->backend->start(dev);
		if (rc != 0) {
			d->running = false;
			pm_unlock(d);
		}
		return rc;
	case DMIC_TRIGGER_STOP:
		if (!d->running) {
			return 0;
		}
		rc = d->backend->stop(dev);
		d->running = false;
		pm_unlock(d);
		flush(d);
		return rc;
	default:
		return -ENOTSUP;               /* pause and release would need the receiver kept running: stop and start do the same */
	}
}

static int read_block(const struct device *dev, uint8_t stream, void **buffer, size_t *size, int32_t timeout)
{
	struct esp32_dmic *d = dev->data;
	int rc;

	ARG_UNUSED(stream);
	if (!d->configured) {
		return -EIO;
	}
	rc = k_msgq_get(&d->queue, buffer, SYS_TIMEOUT_MS(timeout));
	if (rc == 0) {
		*size = d->block_size;
	}
	return rc == -ENOMSG ? -EAGAIN : rc;           /* nothing queued and no waiting: the DMIC API's "try again" */
}

const struct _dmic_ops esp32_dmic_api = {
	.configure = configure,
	.trigger = trigger,
	.read = read_block,
};

void esp32_dmic_raw(struct esp32_dmic *d, const uint8_t *raw)
{
	void *block;

	if (!d->running) {
		return;
	}
	if (k_mem_slab_alloc(d->slab, &block, K_NO_WAIT) != 0) {
		d->dropped++;
		return;
	}
	(void)esp32_i2s_to_pcm16(&d->plan, raw, d->plan.dma_bytes, block);
	if (k_msgq_put(&d->queue, &block, K_NO_WAIT) != 0) {
		k_mem_slab_free(d->slab, block);
		d->dropped++;
		return;
	}
	d->delivered++;
}
