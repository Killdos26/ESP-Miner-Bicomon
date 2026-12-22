#include <string.h>
#include "bicomon_upload_task.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_config.h"
#include "utils.h"

#define UPLOAD_PATH "/api/miner/shares"
#define POLL_MS 5000
#define TIMEOUT_MS 10000
#define RETRY_MIN_S 10
#define RETRY_MAX_S 600

static const char *TAG = "bicomon_upload";

typedef struct {
    char *url;
    char *key;
    char *bypass;
} UploadConfig;

static volatile uint32_t next_share;
static volatile uint32_t sent_shares;
static volatile int last_status; // HTTP status of the last upload, -1 when the server was not reached, 0 before the first one

static UploadConfig load_config(void)
{
    return (UploadConfig) {
        .url = nvs_config_get_string(NVS_CONFIG_BICOMON_URL),
        .key = nvs_config_get_string(NVS_CONFIG_BICOMON_KEY),
        .bypass = nvs_config_get_string(NVS_CONFIG_BICOMON_BYPASS),
    };
}

static void free_config(UploadConfig *config)
{
    free(config->url);
    free(config->key);
    free(config->bypass);
}

static bool is_configured(const UploadConfig *config)
{
    return config->url && config->key && config->url[0] && config->key[0];
}

static bool same_string(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

static void add_hex(cJSON *object, const char *name, const uint8_t *data, size_t len)
{
    char *hex = heap_caps_malloc(len * 2 + 1, MALLOC_CAP_SPIRAM);
    if (hex == NULL) return;

    bin2hex(data, len, hex, len * 2 + 1);
    if (name) {
        cJSON_AddStringToObject(object, name, hex);
    } else {
        cJSON_AddItemToArray(object, cJSON_CreateString(hex));
    }
    free(hex);
}

cJSON *bicomon_share_to_json(const BicomonShare *share)
{
    cJSON *entry = cJSON_CreateObject();
    add_hex(entry, "header", share->header, sizeof(share->header));
    cJSON_AddNumberToObject(entry, "difficulty", share->difficulty);
    if (share->proof.coinbase_len > 0) {
        add_hex(entry, "coinbase", share->proof.coinbase, share->proof.coinbase_len);
        cJSON *merkle = cJSON_AddArrayToObject(entry, "merkle");
        for (int i = 0; i < share->proof.merkle_count; i++) {
            add_hex(merkle, NULL, share->proof.merkle[i], 32);
        }
    }

    return entry;
}

cJSON *bicomon_status_to_json(void)
{
    UploadConfig config = load_config();
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "url", config.url ? config.url : "");
    cJSON_AddBoolToObject(root, "keySet", config.key && config.key[0]);
    cJSON_AddBoolToObject(root, "bypassSet", config.bypass && config.bypass[0]);
    cJSON_AddNumberToObject(root, "found", bicomon_shares_total());
    cJSON_AddNumberToObject(root, "sent", sent_shares);
    cJSON_AddNumberToObject(root, "lastStatus", last_status);
    free_config(&config);

    return root;
}

static int post_share(const UploadConfig *config, const BicomonShare *share)
{
    int status = -1;
    char url[128 + sizeof(UPLOAD_PATH)];
    char authorization[128 + sizeof("Bearer ")];
    size_t url_len = strlen(config->url);
    while (url_len > 0 && config->url[url_len - 1] == '/') url_len--;
    snprintf(url, sizeof(url), "%.*s" UPLOAD_PATH, (int)url_len, config->url);
    snprintf(authorization, sizeof(authorization), "Bearer %s", config->key);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddItemToArray(cJSON_AddArrayToObject(root, "shares"), bicomon_share_to_json(share));
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);

    esp_http_client_config_t http_config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = TIMEOUT_MS,
        .transport_type = HTTP_TRANSPORT_OVER_SSL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
        .max_authorization_retries = -1,
    };
    esp_http_client_handle_t client = body ? esp_http_client_init(&http_config) : NULL;
    if (client) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_header(client, "Authorization", authorization);
        if (config->bypass && config->bypass[0]) {
            esp_http_client_set_header(client, "x-vercel-protection-bypass", config->bypass);
        }
        esp_http_client_set_post_field(client, body, strlen(body));

        esp_err_t err = esp_http_client_perform(client);
        int code = esp_http_client_get_status_code(client);
        if (code > 0) {
            status = code; // a 401 also returns an error, but still has a status
        } else {
            ESP_LOGW(TAG, "Upload failed: %s", esp_err_to_name(err));
        }
        esp_http_client_cleanup(client);
    }
    cJSON_free(body);

    return status;
}

void bicomon_upload_task(void *pvParameters)
{
    BicomonShare *share = heap_caps_malloc(sizeof(BicomonShare), MALLOC_CAP_SPIRAM);
    if (share == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for uploads");
        vTaskDelete(NULL);
        return;
    }

    UploadConfig config = load_config();
    int retry_s = 0;
    TickType_t failed_at = 0;

    while (1) {
        UploadConfig new_config = load_config();
        if (!same_string(config.url, new_config.url) || !same_string(config.key, new_config.key) ||
            !same_string(config.bypass, new_config.bypass)) {
            retry_s = 0;
            last_status = 0;
        }
        free_config(&config);
        config = new_config;

        uint32_t total = bicomon_shares_total();
        if (total - next_share > BICOMON_MAX_SHARES) {
            next_share = total - BICOMON_MAX_SHARES;
        }

        bool waiting = retry_s > 0 && xTaskGetTickCount() - failed_at < pdMS_TO_TICKS(retry_s * 1000);
        if (!is_configured(&config) || waiting || !bicomon_shares_get(next_share, share)) {
            vTaskDelay(pdMS_TO_TICKS(POLL_MS));
            continue;
        }

        int status = post_share(&config, share);
        last_status = status;

        if (status >= 200 && status < 300) {
            ESP_LOGI(TAG, "Sent share of difficulty %.0f", share->difficulty);
            sent_shares++;
            next_share++;
            retry_s = 0;
        } else if (status == 400 || status == 413 || status == 422) {
            ESP_LOGW(TAG, "Server refused share with status %d, skipping it", status);
            next_share++;
            retry_s = 0;
        } else {
            // Redirects, 401, 403 and 404 need a settings change, so they go straight to the longest interval
            bool locked = (status >= 300 && status < 400) || status == 401 || status == 403 || status == 404;
            retry_s = locked ? RETRY_MAX_S : retry_s == 0 ? RETRY_MIN_S : retry_s * 2;
            if (retry_s > RETRY_MAX_S) retry_s = RETRY_MAX_S;
            failed_at = xTaskGetTickCount();
            ESP_LOGW(TAG, "Share not sent (status %d), retrying in %d s", status, retry_s);
        }
    }
}
