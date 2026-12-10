#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "hdmi_wake.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DDC_EDID_ADDRESS 0x50
#define DDC_CI_ADDRESS 0x37

typedef struct {
    i2c_master_bus_handle_t bus;
    i2c_master_dev_handle_t edid_dev;
    i2c_master_dev_handle_t ddc_dev;
    SemaphoreHandle_t lock;
} ddc_bus_t;

typedef struct {
    uint16_t current_value;
    uint16_t maximum_value;
    bool present;
} ddc_vcp_value_t;

#define DDC_VCP_POWER_MODE 0xD6
#define DDC_POWER_MODE_ON 0x01

typedef enum {
    DDC_WAKE_RECONNECT_AUTO, /* pulse only when DDC power-on did not report the display on */
    DDC_WAKE_RECONNECT_ALWAYS,
    DDC_WAKE_RECONNECT_NEVER,
} ddc_wake_reconnect_t;

typedef struct {
    ddc_wake_reconnect_t reconnect;
    uint32_t off_ms;   /* HDMI +5 V off time when a reconnect pulse runs */
    uint8_t probe_vcp; /* fallback liveness probe when the display cannot report VCP 0xD6 */
} ddc_wake_request_t;

typedef struct {
    bool power_on_sent;   /* the VCP 0xD6 "on" write was acknowledged on the bus */
    bool reconnected;     /* the HDMI +5 V reconnect pulse ran */
    bool hpd;             /* HPD level after the pulse; only meaningful when reconnected */
    bool ddc_responding;  /* a valid DDC/CI reply arrived after the last wake step */
    uint8_t power_mode;   /* VCP 0xD6 readback, 0 when the display does not report it */
} ddc_wake_result_t;

/* Wake ladder: DDC/CI power-on (VCP 0xD6), then, on boards with the reconnect
 * circuit, an HDMI +5 V cycle followed by a second power-on. ESP_OK means the
 * sequence ran; it does not prove the panel lit. DDC_WAKE_RECONNECT_ALWAYS
 * returns ESP_ERR_NOT_SUPPORTED on builds without the circuit. */
esp_err_t ddc_wake_display(ddc_bus_t *bus, const ddc_wake_request_t *request, ddc_wake_result_t *result);

/* Best-effort DDC/CI power-on, spaced so another command may follow directly. */
esp_err_t ddc_power_on(ddc_bus_t *bus);

bool ddc_input_source_value_is_usable(uint8_t vcp_code, const ddc_vcp_value_t *value);

esp_err_t ddc_init(ddc_bus_t *bus, int sda_gpio, int scl_gpio, uint32_t speed_hz);
esp_err_t ddc_read_edid(ddc_bus_t *bus, uint8_t *buffer, size_t len);
esp_err_t ddc_set_vcp(ddc_bus_t *bus, uint8_t vcp_code, uint16_t value);
esp_err_t ddc_get_vcp(ddc_bus_t *bus, uint8_t vcp_code, ddc_vcp_value_t *value);
esp_err_t ddc_set_vcp_for_destination(ddc_bus_t *bus, uint8_t ddc_dest, uint8_t vcp_code, uint16_t value);
esp_err_t ddc_get_vcp_for_destination(ddc_bus_t *bus, uint8_t ddc_dest, uint8_t vcp_code, ddc_vcp_value_t *value);
esp_err_t ddc_set_input_source(ddc_bus_t *bus, uint8_t value);
esp_err_t ddc_get_input_source_standard(ddc_bus_t *bus, ddc_vcp_value_t *value);
esp_err_t ddc_get_input_source_alternate(ddc_bus_t *bus, ddc_vcp_value_t *value);
esp_err_t ddc_get_input_source(ddc_bus_t *bus, ddc_vcp_value_t *value);
esp_err_t ddc_query_capabilities(ddc_bus_t *bus, char *buffer, size_t len);
size_t ddc_extract_vcp_values(const char *caps, uint8_t feature_code, uint8_t *values, size_t max_values);

#ifdef __cplusplus
}
#endif
