/* Which capability record this image carries (chosen by Kconfig MF_MODEL). Shared by the application and the benchmark image. */
#include <zephyr/kernel.h>

#include "mf_app.h"

extern const mf_capability_t mf_cap_dk2, mf_cap_dk1, mf_cap_cv1, mf_cap_clip, mf_cap_xiao_esp32s3, mf_cap_esp32s3_i2s, mf_cap_esp32s3_pdm;

const mf_capability_t *mf_app_model(void)
{
#if defined(CONFIG_MF_MODEL_DK1)
	return &mf_cap_dk1;
#elif defined(CONFIG_MF_MODEL_CV1)
	return &mf_cap_cv1;
#elif defined(CONFIG_MF_MODEL_CLIP)
	return &mf_cap_clip;
#elif defined(CONFIG_MF_MODEL_XIAO_ESP32S3)
	return &mf_cap_xiao_esp32s3;
#elif defined(CONFIG_MF_MODEL_ESP32S3_I2S)
	return &mf_cap_esp32s3_i2s;
#elif defined(CONFIG_MF_MODEL_ESP32S3_PDM)
	return &mf_cap_esp32s3_pdm;
#else
	return &mf_cap_dk2;
#endif
}
