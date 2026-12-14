/*
 * The encoder the recorder calls once per 20 ms frame (core/mf_rec.h, mf_encode_fn): Opus, mono, 32 kbit/s, 16 kHz.
 *
 * The setup is the current Omi firmware's (texzel-app/omi/firmware/omi/src/lib/core/codec.c and config.h), which runs on the DK2 today:
 * restricted low delay, so CELT only (no SILK: the encoder state is 7 KB instead of 11 KB on a chip with 256 KB), 32 kbit/s with variable
 * bit rate left unconstrained, complexity 3, signal voice, a 16 bit input, no DTX, no in band FEC, no loss compensation. The library is
 * Seeed's reSpeaker_Clip module (BSD 3 clause), built when CONFIG_OPUS_CODEC is set, and the same sources for the host on native_sim.
 */
#include <errno.h>

#include <opus.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "mf_zephyr.h"

LOG_MODULE_REGISTER(mf_encoder, LOG_LEVEL_INF);

#define BITRATE 32000
#define COMPLEXITY 3

static uint8_t state[CONFIG_MF_OPUS_STATE_BYTES] __aligned(8);

int mf_port_encoder_init(void)
{
	OpusEncoder *enc = (OpusEncoder *)state;
	int rc;

	if ((size_t)opus_encoder_get_size(1) > sizeof(state)) {
		LOG_ERR("Opus needs %d bytes, MF_OPUS_STATE_BYTES is %u", opus_encoder_get_size(1), (unsigned int)sizeof(state));
		return -ENOMEM;
	}
	rc = opus_encoder_init(enc, 16000, 1, OPUS_APPLICATION_RESTRICTED_LOWDELAY);
	if (rc != OPUS_OK) {
		return -EINVAL;
	}
	if (opus_encoder_ctl(enc, OPUS_SET_BITRATE(BITRATE)) != OPUS_OK || opus_encoder_ctl(enc, OPUS_SET_VBR(1)) != OPUS_OK ||
	    opus_encoder_ctl(enc, OPUS_SET_VBR_CONSTRAINT(0)) != OPUS_OK || opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(COMPLEXITY)) != OPUS_OK ||
	    opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE)) != OPUS_OK || opus_encoder_ctl(enc, OPUS_SET_LSB_DEPTH(16)) != OPUS_OK ||
	    opus_encoder_ctl(enc, OPUS_SET_DTX(0)) != OPUS_OK || opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(0)) != OPUS_OK ||
	    opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(0)) != OPUS_OK) {
		return -EINVAL;
	}
	LOG_INF("Opus encoder: %d of %u bytes of state", opus_encoder_get_size(1), (unsigned int)sizeof(state));
	return 0;
}

int mf_port_encode(void *ctx, const int16_t *pcm, uint8_t *out, uint16_t cap)
{
	int n;

	ARG_UNUSED(ctx);
	n = opus_encode((OpusEncoder *)state, pcm, MF_FRAME_SAMPLES, out, cap);
	return n > 0 ? n : -EIO;
}

const char *mf_port_encoder_name(void)
{
	return "opus";
}
