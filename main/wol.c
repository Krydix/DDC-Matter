#include "wol.h"

#include <string.h>

#include "config.h"
#include "esp_check.h"
#include "esp_netif.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"

#define WOL_MAC_LEN 6
#define WOL_MAC_REPEATS 16
#define WOL_PORT 9

static const char *TAG = "wol";

static in_addr_t broadcast_address(void)
{
    static const char *const kIfKeys[] = {"WIFI_STA_DEF", "ETH_DEF"};
    for (size_t index = 0; index < sizeof(kIfKeys) / sizeof(kIfKeys[0]); ++index) {
        esp_netif_t *netif = esp_netif_get_handle_from_ifkey(kIfKeys[index]);
        esp_netif_ip_info_t ip_info = {0};
        if (netif != NULL && esp_netif_get_ip_info(netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0 &&
            ip_info.netmask.addr != 0) {
            return ip_info.ip.addr | ~ip_info.netmask.addr;
        }
    }
    return INADDR_BROADCAST;
}

esp_err_t wol_send_magic_packet(const char *mac)
{
    uint8_t mac_bytes[WOL_MAC_LEN] = {0};
    uint8_t payload[WOL_MAC_LEN * (1 + WOL_MAC_REPEATS)];
    ESP_RETURN_ON_FALSE(config_parse_wol_mac(mac, mac_bytes), ESP_ERR_INVALID_ARG, TAG, "invalid wol mac");

    memset(payload, 0xFF, WOL_MAC_LEN);
    for (size_t repeat = 1; repeat <= WOL_MAC_REPEATS; ++repeat) {
        memcpy(payload + repeat * WOL_MAC_LEN, mac_bytes, WOL_MAC_LEN);
    }

    struct sockaddr_in destination = {
        .sin_family = AF_INET,
        .sin_port = htons(WOL_PORT),
        .sin_addr.s_addr = broadcast_address(),
    };

    int socket_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    ESP_RETURN_ON_FALSE(socket_fd >= 0, ESP_FAIL, TAG, "wol socket create failed");

    int broadcast_enabled = 1;
    ssize_t sent = -1;
    if (setsockopt(socket_fd, SOL_SOCKET, SO_BROADCAST, &broadcast_enabled, sizeof(broadcast_enabled)) == 0) {
        sent = sendto(socket_fd, payload, sizeof(payload), 0, (struct sockaddr *)&destination, sizeof(destination));
    }
    close(socket_fd);
    return sent == (ssize_t)sizeof(payload) ? ESP_OK : ESP_FAIL;
}
