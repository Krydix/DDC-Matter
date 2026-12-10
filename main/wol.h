#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Broadcasts a Wake-on-LAN magic packet for a "AA:BB:CC:DD:EE:FF" MAC on the
 * primary IPv4 interface's subnet (limited broadcast when none has an address). */
esp_err_t wol_send_magic_packet(const char *mac);

#ifdef __cplusplus
}
#endif
