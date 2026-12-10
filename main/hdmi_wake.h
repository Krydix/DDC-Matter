#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HDMI_WAKE_DEFAULT_OFF_MS 2000
#define HDMI_WAKE_MIN_OFF_MS 100
#define HDMI_WAKE_MAX_OFF_MS 5000

bool hdmi_wake_supported(void);
/* Caller must hold the DDC bus lock for the entire pulse. GPIO initialization
 * is lazy: this function does not run automatically during commissioning. */
esp_err_t hdmi_wake_pulse(uint32_t off_ms, bool *hpd);

#ifdef __cplusplus
}
#endif
