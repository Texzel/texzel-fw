/*
 * The encoder where Opus is not built (only the ESP32 S3 spike, until its toolchain carries the library; every Nordic board and
 * native_sim encode with Opus): a stand in that
 * keeps the packet size and rate of the real one (80 bytes a frame, 4 KB a second) and keeps the audio recognisable, so the ring, the
 * hash and the pre-roll behave as they will with Opus. It is not audio: eight samples per frame, every 40th one, 8 bits each, then the
 * level. Never ship an image with this.
 */
#include <errno.h>
#include <string.h>

#include "mf_zephyr.h"

#define PACKET 80u

int mf_port_encoder_init(void)
{
	return 0;
}

int mf_port_encode(void *ctx, const int16_t *pcm, uint8_t *out, uint16_t cap)
{
	(void)ctx;
	if (cap < PACKET) {
		return -ENOSPC;
	}
	memset(out, 0, PACKET);
	for (unsigned int i = 0; i < MF_FRAME_SAMPLES / 40u; i++) {
		out[i] = (uint8_t)(pcm[i * 40u] >> 8);
	}
	return (int)PACKET;
}

const char *mf_port_encoder_name(void)
{
	return "stub";
}
