#include "webserver.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"

static const char *TAG = "webserver";
static const size_t HTTPD_STACK_SIZE = 4096;
static const uint16_t HTTPD_MAX_OPEN_SOCKETS = 4;
static const uint16_t HTTPD_MAX_RESP_HEADERS = 4;
static const uint16_t HTTPD_BACKLOG_CONN = 2;
static webserver_context_t *s_ctx;

typedef enum {
    BODY_READ_OK,
    BODY_READ_MISSING,
    BODY_READ_TOO_LARGE,
    BODY_READ_FAILED,
} body_read_result_t;

typedef struct {
    uint8_t brightness_vcp;
    uint8_t contrast_vcp;
} level_request_t;

static bool is_standard_level_vcp(bool contrast, uint8_t vcp)
{
    return contrast ? (vcp == 0x12) : (vcp == 0x10);
}

extern const uint8_t frontend_index_html_start[] asm("_binary_index_html_start");
extern const uint8_t frontend_index_html_end[] asm("_binary_index_html_end");

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *message)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, message);
}

static esp_err_t send_json_text(httpd_req_t *req, const char *text)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, text);
}

/* Sends and frees a response document; NULL reports an allocation failure. */
static esp_err_t send_json(httpd_req_t *req, cJSON *json)
{
    char *text = json != NULL ? cJSON_PrintUnformatted(json) : NULL;
    cJSON_Delete(json);
    if (text == NULL) {
        return send_error(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"out of memory\"}");
    }
    esp_err_t err = send_json_text(req, text);
    free(text);
    return err;
}

static body_read_result_t receive_body(httpd_req_t *req, char *body, size_t body_size)
{
    static const uint8_t MAX_RECV_TIMEOUTS = 3;
    if (req->content_len <= 0) {
        return BODY_READ_MISSING;
    }
    if ((size_t)req->content_len >= body_size) {
        return BODY_READ_TOO_LARGE;
    }

    size_t total = 0;
    uint8_t timeout_count = 0;
    while (total < (size_t)req->content_len) {
        int received = httpd_req_recv(req, body + total, req->content_len - total);
        if (received == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeout_count >= MAX_RECV_TIMEOUTS) {
                return BODY_READ_FAILED;
            }
            continue;
        }
        if (received <= 0) {
            return BODY_READ_FAILED;
        }
        total += (size_t)received;
    }
    body[total] = '\0';
    return BODY_READ_OK;
}

static esp_err_t send_body_read_error(httpd_req_t *req, body_read_result_t result)
{
    if (result == BODY_READ_TOO_LARGE) {
        return send_error(req, "413 Payload Too Large", "{\"ok\":false,\"error\":\"request body too large\"}");
    }
    if (result == BODY_READ_MISSING) {
        return send_error(req, "400 Bad Request", "{\"ok\":false,\"error\":\"missing body\"}");
    }
    return send_error(req, "400 Bad Request", "{\"ok\":false,\"error\":\"incomplete body\"}");
}

/* Reads and parses a JSON object body. On failure the error response has
 * already been sent and *json is NULL; the caller just returns the result. */
static esp_err_t read_json_body(httpd_req_t *req, char *body, size_t body_size, cJSON **json)
{
    *json = NULL;
    body_read_result_t body_result = receive_body(req, body, body_size);
    if (body_result != BODY_READ_OK) {
        return send_body_read_error(req, body_result);
    }
    cJSON *parsed = cJSON_Parse(body);
    if (!cJSON_IsObject(parsed)) {
        cJSON_Delete(parsed);
        return send_error(req, "400 Bad Request", "{\"ok\":false,\"error\":\"invalid json\"}");
    }
    *json = parsed;
    return ESP_OK;
}

static bool json_integer_in_range(const cJSON *item, int minimum, int maximum)
{
    return cJSON_IsNumber(item) && item->valuedouble >= minimum && item->valuedouble <= maximum &&
           item->valuedouble == (double)item->valueint;
}

static bool json_number_is_u8(const cJSON *item)
{
    return json_integer_in_range(item, 0, UINT8_MAX);
}

static bool json_string_equals(const cJSON *item, const char *text)
{
    return cJSON_IsString(item) && item->valuestring != NULL && strcmp(item->valuestring, text) == 0;
}

static bool parse_u8_text(const char *text, uint8_t *value)
{
    char *end = NULL;
    unsigned long parsed = strtoul(text, &end, 0);
    if (text[0] == '\0' || end == text || *end != '\0' || parsed > UINT8_MAX) {
        return false;
    }
    *value = (uint8_t)parsed;
    return true;
}

static cJSON *build_config_json(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "pnpId", s_ctx->config->pnp_id);
    cJSON_AddStringToObject(root, "monitorName", s_ctx->config->monitor_name);
    cJSON_AddBoolToObject(root, "dbMatch", s_ctx->config->db_match);
    cJSON_AddBoolToObject(root, "profileCached", s_ctx->config->profile_cached);
    cJSON_AddBoolToObject(root, "userOverride", s_ctx->config->user_override);
    cJSON_AddNumberToObject(root, "brightnessVcp", s_ctx->config->brightness_vcp);
    cJSON_AddNumberToObject(root, "contrastVcp", s_ctx->config->contrast_vcp);
    cJSON_AddStringToObject(root, "profileUrl", s_ctx->profile->url);
    cJSON_AddBoolToObject(root, "hdmiReconnectSupported", hdmi_wake_supported());

    cJSON *inputs = cJSON_AddArrayToObject(root, "inputs");
    for (size_t i = 0; i < INPUT_SLOT_COUNT; ++i) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "slot", i);
        cJSON_AddNumberToObject(item, "value", s_ctx->config->inputs[i].value);
        cJSON_AddBoolToObject(item, "enabled", s_ctx->config->inputs[i].enabled);
        cJSON_AddStringToObject(item, "name", s_ctx->config->inputs[i].name);
        cJSON_AddStringToObject(item, "wakeOnLanMac", s_ctx->config->inputs[i].wol_mac);
        cJSON_AddItemToArray(inputs, item);
    }
    return root;
}

static void init_level_request(level_request_t *request)
{
    request->brightness_vcp = s_ctx->config->brightness_vcp;
    request->contrast_vcp = s_ctx->config->contrast_vcp;
}

static void parse_level_query(httpd_req_t *req, level_request_t *request)
{
    char query[96] = {0};
    if (httpd_req_get_url_query_len(req) <= 0) {
        return;
    }
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        return;
    }

    char value[8] = {0};
    if (httpd_query_key_value(query, "brightnessVcp", value, sizeof(value)) == ESP_OK) {
        parse_u8_text(value, &request->brightness_vcp);
    }
    if (httpd_query_key_value(query, "contrastVcp", value, sizeof(value)) == ESP_OK) {
        parse_u8_text(value, &request->contrast_vcp);
    }
}

static void parse_level_json(cJSON *json, level_request_t *request)
{
    cJSON *brightness = cJSON_GetObjectItemCaseSensitive(json, "brightnessVcp");
    cJSON *contrast = cJSON_GetObjectItemCaseSensitive(json, "contrastVcp");
    if (json_number_is_u8(brightness)) {
        request->brightness_vcp = (uint8_t)brightness->valueint;
    }
    if (json_number_is_u8(contrast)) {
        request->contrast_vcp = (uint8_t)contrast->valueint;
    }
}

static cJSON *build_levels_json(const level_request_t *request)
{
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }

    const struct {
        const char *name;
        bool contrast;
    } level_defs[] = {
        {"brightness", false},
        {"contrast", true},
    };

    for (size_t index = 0; index < sizeof(level_defs) / sizeof(level_defs[0]); ++index) {
        uint8_t vcp = level_defs[index].contrast ? request->contrast_vcp : request->brightness_vcp;
        ddc_vcp_value_t value = {};
        esp_err_t err = s_ctx->get_level ? s_ctx->get_level(level_defs[index].contrast, vcp, &value, s_ctx->ctx) : ESP_FAIL;
        bool write_only = (err != ESP_OK || !value.present) && is_standard_level_vcp(level_defs[index].contrast, vcp);

        cJSON *item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "vcp", vcp);
        cJSON_AddBoolToObject(item, "present", err == ESP_OK && value.present);
        cJSON_AddBoolToObject(item, "writeOnly", write_only);
        cJSON_AddNumberToObject(item, "current", value.current_value);
        cJSON_AddNumberToObject(item, "maximum", value.maximum_value > 0 ? value.maximum_value : (write_only ? 100 : 0));
        cJSON_AddItemToObject(root, level_defs[index].name, item);
    }

    return root;
}

static cJSON *build_input_source_json(void)
{
    web_input_source_state_t input_state = {};
    esp_err_t err = s_ctx->get_input_source_state ? s_ctx->get_input_source_state(&input_state, s_ctx->ctx) : ESP_FAIL;

    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }

    cJSON_AddBoolToObject(root, "ok", err == ESP_OK);

    const struct {
        const char *name;
        const ddc_vcp_value_t *value;
        uint8_t vcp;
    } defs[] = {
        {"standard", &input_state.standard, 0x60},
        {"alternate", &input_state.alternate, 0xF4},
        {"resolved", &input_state.resolved, 0x00},
    };

    for (size_t index = 0; index < sizeof(defs) / sizeof(defs[0]); ++index) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddBoolToObject(item, "present", defs[index].value->present);
        cJSON_AddNumberToObject(item, "current", defs[index].value->current_value);
        cJSON_AddNumberToObject(item, "maximum", defs[index].value->maximum_value);
        cJSON_AddNumberToObject(item, "vcp", defs[index].vcp);
        cJSON_AddItemToObject(root, defs[index].name, item);
    }

    cJSON_AddNumberToObject(root, "matchedSlot", input_state.matched_slot);
    cJSON_AddStringToObject(root, "matchedName", input_state.matched_name);
    return root;
}

static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char *)frontend_index_html_start,
                           frontend_index_html_end - frontend_index_html_start);
}

static esp_err_t get_config_handler(httpd_req_t *req)
{
    return send_json(req, build_config_json());
}

static esp_err_t get_levels_handler(httpd_req_t *req)
{
    level_request_t request = {};
    init_level_request(&request);
    parse_level_query(req, &request);
    return send_json(req, build_levels_json(&request));
}

static esp_err_t get_input_source_handler(httpd_req_t *req)
{
    return send_json(req, build_input_source_json());
}

/* Applies a config document to *updated. Returns NULL on success, otherwise
 * the JSON error body for a 400 response. */
static const char *parse_config_json(const cJSON *json, display_config_t *updated)
{
    cJSON *brightness = cJSON_GetObjectItemCaseSensitive(json, "brightnessVcp");
    cJSON *contrast = cJSON_GetObjectItemCaseSensitive(json, "contrastVcp");
    cJSON *inputs = cJSON_GetObjectItemCaseSensitive(json, "inputs");
    if (brightness != NULL && !json_number_is_u8(brightness)) {
        return "{\"ok\":false,\"error\":\"invalid brightness VCP\"}";
    }
    if (contrast != NULL && !json_number_is_u8(contrast)) {
        return "{\"ok\":false,\"error\":\"invalid contrast VCP\"}";
    }
    if (inputs != NULL && (!cJSON_IsArray(inputs) || cJSON_GetArraySize(inputs) > INPUT_SLOT_COUNT)) {
        return "{\"ok\":false,\"error\":\"invalid inputs array\"}";
    }
    if (brightness != NULL) {
        updated->brightness_vcp = (uint8_t)brightness->valueint;
    }
    if (contrast != NULL) {
        updated->contrast_vcp = (uint8_t)contrast->valueint;
    }

    input_slot_t *slot = updated->inputs;
    cJSON *input = NULL;
    cJSON_ArrayForEach(input, inputs) {
        cJSON *value = cJSON_GetObjectItemCaseSensitive(input, "value");
        cJSON *enabled = cJSON_GetObjectItemCaseSensitive(input, "enabled");
        cJSON *name = cJSON_GetObjectItemCaseSensitive(input, "name");
        cJSON *wake_on_lan_mac = cJSON_GetObjectItemCaseSensitive(input, "wakeOnLanMac");
        if (!cJSON_IsObject(input) || (value != NULL && !json_number_is_u8(value)) ||
            (enabled != NULL && !cJSON_IsBool(enabled)) ||
            (name != NULL && (!cJSON_IsString(name) || name->valuestring == NULL ||
                              strlen(name->valuestring) >= sizeof(slot->name)))) {
            return "{\"ok\":false,\"error\":\"invalid input mapping\"}";
        }
        if (value != NULL) {
            slot->value = (uint8_t)value->valueint;
        }
        if (enabled != NULL) {
            slot->enabled = cJSON_IsTrue(enabled);
        }
        if (name != NULL) {
            strlcpy(slot->name, name->valuestring, sizeof(slot->name));
        }
        if (wake_on_lan_mac != NULL &&
            (!cJSON_IsString(wake_on_lan_mac) || wake_on_lan_mac->valuestring == NULL ||
             config_normalize_wol_mac(wake_on_lan_mac->valuestring, slot->wol_mac, sizeof(slot->wol_mac)) != ESP_OK)) {
            return "{\"ok\":false,\"error\":\"invalid Wake-on-LAN MAC\"}";
        }
        ++slot;
    }
    updated->user_override = true;
    return NULL;
}

static esp_err_t save_config_handler(httpd_req_t *req)
{
    const size_t body_capacity = 1536;
    char *body = calloc(1, body_capacity);
    if (body == NULL) {
        return send_error(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"out of memory\"}");
    }

    cJSON *json = NULL;
    esp_err_t err = read_json_body(req, body, body_capacity, &json);
    free(body);
    if (json == NULL) {
        return err;
    }

    display_config_t updated = *s_ctx->config;
    const char *parse_error = parse_config_json(json, &updated);
    cJSON_Delete(json);
    if (parse_error != NULL) {
        return send_error(req, "400 Bad Request", parse_error);
    }
    if (s_ctx->apply_config(&updated, s_ctx->ctx) != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"save failed\"}");
    }
    return send_json_text(req, "{\"ok\":true}");
}

static esp_err_t test_input_handler(httpd_req_t *req)
{
    char body[128] = {0};
    cJSON *json = NULL;
    esp_err_t err = read_json_body(req, body, sizeof(body), &json);
    if (json == NULL) {
        return err;
    }
    cJSON *value = cJSON_GetObjectItemCaseSensitive(json, "value");
    err = json_number_is_u8(value) && s_ctx->test_input ?
        s_ctx->test_input((uint8_t)value->valueint, s_ctx->ctx) : ESP_ERR_INVALID_ARG;
    cJSON_Delete(json);
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"test failed\"}");
    }
    return send_json_text(req, "{\"ok\":true}");
}

static esp_err_t probe_inputs_handler(httpd_req_t *req)
{
    esp_err_t err = s_ctx->probe_inputs ? s_ctx->probe_inputs(s_ctx->ctx) : ESP_ERR_NOT_SUPPORTED;
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"probe failed\"}");
    }
    return get_config_handler(req);
}

static esp_err_t set_level_handler(httpd_req_t *req)
{
    char body[160] = {0};
    cJSON *json = NULL;
    esp_err_t err = read_json_body(req, body, sizeof(body), &json);
    if (json == NULL) {
        return err;
    }

    cJSON *kind = cJSON_GetObjectItemCaseSensitive(json, "kind");
    cJSON *value = cJSON_GetObjectItemCaseSensitive(json, "value");
    level_request_t request = {};
    init_level_request(&request);
    parse_level_json(json, &request);
    bool contrast = json_string_equals(kind, "contrast");
    bool brightness = json_string_equals(kind, "brightness");
    uint8_t requested_value = json_number_is_u8(value) ? (uint8_t)value->valueint : 0;
    uint8_t vcp = contrast ? request.contrast_vcp : request.brightness_vcp;
    err = (brightness || contrast) && json_number_is_u8(value) && s_ctx->set_level ?
        s_ctx->set_level(contrast, vcp, requested_value, s_ctx->ctx) :
        ESP_ERR_INVALID_ARG;
    cJSON_Delete(json);

    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"level write failed\"}");
    }

    cJSON *response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddStringToObject(response, "kind", contrast ? "contrast" : "brightness");
    cJSON_AddNumberToObject(response, "value", requested_value);
    cJSON_AddNumberToObject(response, "vcp", vcp);
    return send_json(req, response);
}

static esp_err_t detect_handler(httpd_req_t *req)
{
    char query[64] = {0};
    bool refresh = false;
    if (httpd_req_get_url_query_len(req) > 0 &&
        httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char value[8] = {0};
        if (httpd_query_key_value(query, "refresh_db", value, sizeof(value)) == ESP_OK && strcmp(value, "1") == 0) {
            refresh = true;
        }
    }
    esp_err_t err = refresh ? s_ctx->refresh_db(s_ctx->ctx) : s_ctx->detect(s_ctx->ctx);
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"detect failed\"}");
    }
    return get_config_handler(req);
}

static esp_err_t open_commissioning_window_handler(httpd_req_t *req)
{
    esp_err_t err = s_ctx->open_commissioning_window ? s_ctx->open_commissioning_window(s_ctx->ctx) : ESP_ERR_NOT_SUPPORTED;
    if (err == ESP_ERR_TIMEOUT) {
        return send_error(req, "504 Gateway Timeout",
                          "{\"ok\":false,\"error\":\"commissioning window request timed out\"}");
    }
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error",
                          "{\"ok\":false,\"error\":\"commissioning window failed\"}");
    }

    return send_json_text(req, "{\"ok\":true,\"timeoutSeconds\":900}");
}

static bool parse_wake_reconnect(const cJSON *item, ddc_wake_reconnect_t *reconnect)
{
    static const struct {
        const char *name;
        ddc_wake_reconnect_t mode;
    } modes[] = {
        {"auto", DDC_WAKE_RECONNECT_AUTO},
        {"always", DDC_WAKE_RECONNECT_ALWAYS},
        {"never", DDC_WAKE_RECONNECT_NEVER},
    };
    for (size_t index = 0; index < sizeof(modes) / sizeof(modes[0]); ++index) {
        if (json_string_equals(item, modes[index].name)) {
            *reconnect = modes[index].mode;
            return true;
        }
    }
    return false;
}

static esp_err_t wake_display_handler(httpd_req_t *req)
{
    if (s_ctx->wake_display == NULL) {
        return send_error(req, "501 Not Implemented", "{\"ok\":false,\"error\":\"wake is not available\"}");
    }

    ddc_wake_request_t request = {
        .reconnect = DDC_WAKE_RECONNECT_AUTO,
        .off_ms = HDMI_WAKE_DEFAULT_OFF_MS,
    };
    if (req->content_len > 0) {
        char body[96] = {0};
        cJSON *json = NULL;
        esp_err_t err = read_json_body(req, body, sizeof(body), &json);
        if (json == NULL) {
            return err;
        }
        cJSON *duration = cJSON_GetObjectItemCaseSensitive(json, "offMs");
        cJSON *reconnect = cJSON_GetObjectItemCaseSensitive(json, "reconnect");
        const char *parse_error = NULL;
        if (duration != NULL && !json_integer_in_range(duration, HDMI_WAKE_MIN_OFF_MS, HDMI_WAKE_MAX_OFF_MS)) {
            parse_error = "{\"ok\":false,\"error\":\"offMs must be an integer from 100 to 5000\"}";
        } else if (reconnect != NULL && !parse_wake_reconnect(reconnect, &request.reconnect)) {
            parse_error = "{\"ok\":false,\"error\":\"reconnect must be auto, always or never\"}";
        } else if (duration != NULL) {
            request.off_ms = (uint32_t)duration->valueint;
        }
        cJSON_Delete(json);
        if (parse_error != NULL) {
            return send_error(req, "400 Bad Request", parse_error);
        }
    }

    web_wake_result_t result = {0};
    esp_err_t err = s_ctx->wake_display(&request, &result, s_ctx->ctx);
    if (err == ESP_ERR_NOT_SUPPORTED) {
        return send_error(req, "501 Not Implemented",
                          "{\"ok\":false,\"error\":\"HDMI reconnect hardware is not enabled in this firmware\"}");
    }
    if (err == ESP_ERR_TIMEOUT) {
        return send_error(req, "409 Conflict", "{\"ok\":false,\"error\":\"Monitor bus is busy; try again shortly\"}");
    }
    if (err != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "{\"ok\":false,\"error\":\"wake sequence failed\"}");
    }

    cJSON *response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "ok", true);
    cJSON_AddBoolToObject(response, "powerOnSent", result.ddc.power_on_sent);
    cJSON_AddBoolToObject(response, "reconnected", result.ddc.reconnected);
    if (result.ddc.reconnected) {
        cJSON_AddNumberToObject(response, "offMs", request.off_ms);
        cJSON_AddBoolToObject(response, "hpd", result.ddc.hpd);
    }
    cJSON_AddBoolToObject(response, "ddcResponding", result.ddc.ddc_responding);
    cJSON_AddNumberToObject(response, "powerMode", result.ddc.power_mode);
    cJSON_AddBoolToObject(response, "inputRestored", result.input_restored);
    return send_json(req, response);
}

/* One row per route; max_uri_handlers is sized from this table. */
static const httpd_uri_t kRoutes[] = {
    {.uri = "/", .method = HTTP_GET, .handler = index_handler},
    {.uri = "/api/config", .method = HTTP_GET, .handler = get_config_handler},
    {.uri = "/api/config", .method = HTTP_POST, .handler = save_config_handler},
    {.uri = "/api/levels", .method = HTTP_GET, .handler = get_levels_handler},
    {.uri = "/api/levels", .method = HTTP_POST, .handler = set_level_handler},
    {.uri = "/api/input-source", .method = HTTP_GET, .handler = get_input_source_handler},
    {.uri = "/api/test", .method = HTTP_POST, .handler = test_input_handler},
    {.uri = "/api/probe-inputs", .method = HTTP_POST, .handler = probe_inputs_handler},
    {.uri = "/api/detect", .method = HTTP_GET, .handler = detect_handler},
    {.uri = "/api/wake", .method = HTTP_POST, .handler = wake_display_handler},
    {.uri = "/api/matter/open-commissioning-window", .method = HTTP_POST, .handler = open_commissioning_window_handler},
};
static const size_t kRouteCount = sizeof(kRoutes) / sizeof(kRoutes[0]);

esp_err_t webserver_start(webserver_context_t *ctx)
{
    s_ctx = ctx;

    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = HTTPD_STACK_SIZE;
    config.max_open_sockets = HTTPD_MAX_OPEN_SOCKETS;
    config.max_uri_handlers = kRouteCount;
    config.max_resp_headers = HTTPD_MAX_RESP_HEADERS;
    config.backlog_conn = HTTPD_BACKLOG_CONN;
    ESP_LOGI(TAG, "starting httpd free_heap=%u internal_heap=%u", (unsigned int)esp_get_free_heap_size(),
             (unsigned int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    esp_err_t err = httpd_start(&server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd start failed: %s", esp_err_to_name(err));
        return err;
    }

    for (size_t index = 0; index < kRouteCount; ++index) {
        err = httpd_register_uri_handler(server, &kRoutes[index]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "%s %s register failed: %s", kRoutes[index].method == HTTP_GET ? "GET" : "POST",
                     kRoutes[index].uri, esp_err_to_name(err));
            httpd_stop(server);
            s_ctx = NULL;
            return err;
        }
    }
    ESP_LOGI(TAG, "web ui HTTP server started on port 80");
    return ESP_OK;
}
