#include "hdmi_wake.h"
#include <stddef.h>

#include "sdkconfig.h"

#if CONFIG_DDCMATTER_HDMI_WAKE
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* V1's external pull-ups make a released output enabled. GPIO34 is input-only;
 * it reads U4's translated HPD output, never the 5 V connector signal directly. */
#define HDMI_POWER_ENABLE GPIO_NUM_26
#define HDMI_DDC_ENABLE GPIO_NUM_27
#define HDMI_HPD_INPUT GPIO_NUM_34

static bool initialized;

static esp_err_t init_pins(void)
{
    if (initialized) {
        return ESP_OK;
    }
    /* Preload released outputs before enabling the drivers: no boot-time pulse. */
    esp_err_t err = gpio_set_level(HDMI_POWER_ENABLE, 1);
    if (err != ESP_OK) return err;
    err = gpio_set_level(HDMI_DDC_ENABLE, 1);
    if (err != ESP_OK) return err;
    const gpio_config_t outputs = {
        .pin_bit_mask = (1ULL << HDMI_POWER_ENABLE) | (1ULL << HDMI_DDC_ENABLE),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&outputs);
    if (err != ESP_OK) return err;
    const gpio_config_t input = {
        .pin_bit_mask = 1ULL << HDMI_HPD_INPUT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&input);
    if (err == ESP_OK) initialized = true;
    return err;
}
#endif

bool hdmi_wake_supported(void)
{
#if CONFIG_DDCMATTER_HDMI_WAKE
    return true;
#else
    return false;
#endif
}

esp_err_t hdmi_wake_pulse(uint32_t off_ms, bool *hpd)
{
    if (hpd == NULL || off_ms < HDMI_WAKE_MIN_OFF_MS || off_ms > HDMI_WAKE_MAX_OFF_MS) {
        return ESP_ERR_INVALID_ARG;
    }
    *hpd = false;
#if CONFIG_DDCMATTER_HDMI_WAKE
    esp_err_t err = init_pins();
    if (err != ESP_OK) return err;

    err = gpio_set_level(HDMI_DDC_ENABLE, 0);
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(20));
        err = gpio_set_level(HDMI_POWER_ENABLE, 0);
        if (err == ESP_OK) vTaskDelay(pdMS_TO_TICKS(off_ms));
    }

    /* Always attempt to restore both enables, including after an earlier error.
     * The web client disconnecting cannot interrupt this synchronous cleanup. */
    esp_err_t restore_power = gpio_set_level(HDMI_POWER_ENABLE, 1);
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_err_t restore_ddc = gpio_set_level(HDMI_DDC_ENABLE, 1);
    vTaskDelay(pdMS_TO_TICKS(100));
    *hpd = gpio_get_level(HDMI_HPD_INPUT) != 0;
    if (err != ESP_OK) return err;
    if (restore_power != ESP_OK) return restore_power;
    return restore_ddc;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}
