#include <pthread.h>
#include <string.h>
#include "bicomon_upload_task.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_config.h"
#include "utils.h"

#define DEFAULT_URL "https://bicomon.vercel.app"
#define UPLOAD_PATH "/api/miner/shares"
#define LOGIN_PATH "/api/miner/login?lang=en"
#define MAX_PATH_LEN 32
#define MAX_RESPONSE 512
#define DEVICE_KEY_PREFIX "bcd_"
#define DEVICE_KEY_BYTES 32
#define POLL_MS 5000
#define LOGIN_POLL_MS 1000
#define TIMEOUT_MS 10000
#define RETRY_MIN_S 10
#define RETRY_MAX_S 600

static const char *TAG = "bicomon_upload";

typedef struct {
    char *url;
    char *key; // entered by the user before login numbers existed, wins over the device key until the first login
    char *device_key;
    char *bypass;
} UploadConfig;

typedef enum { LOGIN_NONE, LOGIN_WAITING, LOGIN_CODE, LOGIN_GUEST, LOGIN_ERROR } LoginState;

typedef struct {
    LoginState state;
    int status; // HTTP status of a failed request, -1 when the server was not reached
    TickType_t asked_at;
    uint32_t seconds;
    char code[16];
    char address[100];
    char message[200];
} Login;

typedef struct {
    char *data;
    size_t len;
} Response;

static Login login;
static pthread_mutex_t login_lock = PTHREAD_MUTEX_INITIALIZER;
static TaskHandle_t upload_task;

static volatile uint32_t next_share;
static volatile uint32_t sent_shares;
static volatile int last_status; // HTTP status of the last upload, -1 when the server was not reached, 0 before the first one

static UploadConfig load_config(void)
{
    return (UploadConfig) {
        .url = nvs_config_get_string(NVS_CONFIG_BICOMON_URL),
        .key = nvs_config_get_string(NVS_CONFIG_BICOMON_KEY),
        .device_key = nvs_config_get_string(NVS_CONFIG_BICOMON_DEVICE_KEY),
        .bypass = nvs_config_get_string(NVS_CONFIG_BICOMON_BYPASS),
    };
}

static void free_config(UploadConfig *config)
{
    free(config->url);
    free(config->key);
    free(config->device_key);
    free(config->bypass);
}

static bool is_set(const char *value)
{
    return value && value[0];
}

static const char *share_key(const UploadConfig *config)
{
    return is_set(config->key) ? config->key : config->device_key;
}

static bool is_configured(const UploadConfig *config)
{
    return is_set(config->url) && is_set(share_key(config));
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

static uint32_t login_seconds_left(void)
{
    uint32_t passed = (xTaskGetTickCount() - login.asked_at) / configTICK_RATE_HZ;
    return passed < login.seconds ? login.seconds - passed : 0;
}

static cJSON *login_to_json(void)
{
    static const char *names[] = { "none", "waiting", "code", "guest", "error" };
    cJSON *root = cJSON_CreateObject();

    pthread_mutex_lock(&login_lock);
    if (login.state == LOGIN_CODE && login_seconds_left() == 0) {
        memset(&login, 0, sizeof(login));
    }
    cJSON_AddStringToObject(root, "state", names[login.state]);
    if (login.state == LOGIN_CODE) {
        cJSON_AddStringToObject(root, "code", login.code);
        cJSON_AddNumberToObject(root, "secondsLeft", login_seconds_left());
    }
    if (login.address[0]) cJSON_AddStringToObject(root, "address", login.address);
    if (login.message[0]) cJSON_AddStringToObject(root, "message", login.message);
    if (login.state == LOGIN_ERROR) cJSON_AddNumberToObject(root, "status", login.status);
    pthread_mutex_unlock(&login_lock);

    return root;
}

cJSON *bicomon_status_to_json(void)
{
    UploadConfig config = load_config();
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "url", config.url ? config.url : "");
    cJSON_AddBoolToObject(root, "keySet", is_set(share_key(&config)));
    cJSON_AddBoolToObject(root, "bypassSet", is_set(config.bypass));
    cJSON_AddNumberToObject(root, "found", bicomon_shares_total());
    cJSON_AddNumberToObject(root, "sent", sent_shares);
    cJSON_AddNumberToObject(root, "lastStatus", last_status);
    cJSON_AddItemToObject(root, "login", login_to_json());
    free_config(&config);

    return root;
}

static esp_err_t on_http_event(esp_http_client_event_t *event)
{
    Response *response = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_DATA && response) {
        size_t len = event->data_len;
        if (len > MAX_RESPONSE - 1 - response->len) len = MAX_RESPONSE - 1 - response->len;
        memcpy(response->data + response->len, event->data, len);
        response->len += len;
        response->data[response->len] = '\0';
    }
    return ESP_OK;
}

// Takes ownership of root. Response must be NULL or an empty string with room for MAX_RESPONSE bytes.
static int post_json(const UploadConfig *config, const char *path, const char *key, cJSON *root, char *response)
{
    int status = -1;
    char url[128 + MAX_PATH_LEN + 1];
    char authorization[128 + sizeof("Bearer ")];
    size_t url_len = strlen(config->url);
    while (url_len > 0 && config->url[url_len - 1] == '/') url_len--;
    snprintf(url, sizeof(url), "%.*s%s", (int)url_len, config->url, path);
    snprintf(authorization, sizeof(authorization), "Bearer %s", key);

    Response collected = { .data = response };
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
        .event_handler = on_http_event,
        .user_data = response ? &collected : NULL,
    };
    esp_http_client_handle_t client = body ? esp_http_client_init(&http_config) : NULL;
    if (client) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_header(client, "Authorization", authorization);
        if (is_set(config->bypass)) {
            esp_http_client_set_header(client, "x-vercel-protection-bypass", config->bypass);
        }
        esp_http_client_set_post_field(client, body, strlen(body));

        esp_err_t err = esp_http_client_perform(client);
        int code = esp_http_client_get_status_code(client);
        if (code > 0) {
            status = code; // a 401 also returns an error, but still has a status
        } else {
            ESP_LOGW(TAG, "Request failed: %s", esp_err_to_name(err));
        }
        esp_http_client_cleanup(client);
    }
    cJSON_free(body);

    return status;
}

static int post_share(const UploadConfig *config, const BicomonShare *share)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddItemToArray(cJSON_AddArrayToObject(root, "shares"), bicomon_share_to_json(share));

    return post_json(config, UPLOAD_PATH, share_key(config), root, NULL);
}

void bicomon_login_request(void)
{
    char *url = nvs_config_get_string(NVS_CONFIG_BICOMON_URL);
    if (!is_set(url)) {
        nvs_config_set_string(NVS_CONFIG_BICOMON_URL, DEFAULT_URL);
    }
    free(url);

    pthread_mutex_lock(&login_lock);
    memset(&login, 0, sizeof(login));
    login.state = LOGIN_WAITING;
    pthread_mutex_unlock(&login_lock);

    if (upload_task) {
        xTaskNotifyGive(upload_task);
    }
}

static bool login_waiting(void)
{
    pthread_mutex_lock(&login_lock);
    bool waiting = login.state == LOGIN_WAITING;
    pthread_mutex_unlock(&login_lock);

    return waiting;
}

static void copy_string(const cJSON *root, const char *name, char *out, size_t size)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    if (cJSON_IsString(item)) {
        strlcpy(out, item->valuestring, size);
    }
}

// The key never leaves the device except to the Bicomon server. Losing it means losing the login of this miner,
// so it is stored before it is used for the first time.
static void create_device_key(void)
{
    uint8_t random[DEVICE_KEY_BYTES];
    char key[sizeof(DEVICE_KEY_PREFIX) + DEVICE_KEY_BYTES * 2] = DEVICE_KEY_PREFIX;
    esp_fill_random(random, sizeof(random));
    bin2hex(random, sizeof(random), key + strlen(DEVICE_KEY_PREFIX), DEVICE_KEY_BYTES * 2 + 1);
    nvs_config_set_string(NVS_CONFIG_BICOMON_DEVICE_KEY, key);
}

static void request_login(const UploadConfig *config, const BicomonShare *share)
{
    char *response = heap_caps_calloc(1, MAX_RESPONSE, MALLOC_CAP_SPIRAM);
    if (response == NULL) return;

    cJSON *root = cJSON_CreateObject();
    cJSON_AddItemToObject(root, "share", bicomon_share_to_json(share));

    Login result = { .state = LOGIN_ERROR, .asked_at = xTaskGetTickCount() };
    result.status = post_json(config, LOGIN_PATH, config->device_key, root, response);

    cJSON *answer = cJSON_Parse(response);
    free(response);
    if (result.status == 200) {
        char state[8] = "";
        copy_string(answer, "status", state, sizeof(state));
        copy_string(answer, "code", result.code, sizeof(result.code));
        copy_string(answer, "address", result.address, sizeof(result.address));
        const cJSON *seconds = cJSON_GetObjectItemCaseSensitive(answer, "seconds");
        if (strcmp(state, "code") == 0 && result.code[0] && cJSON_IsNumber(seconds) && seconds->valuedouble > 0) {
            result.state = LOGIN_CODE;
            result.seconds = seconds->valuedouble;
        } else if (strcmp(state, "guest") == 0) {
            result.state = LOGIN_GUEST;
        }
        if (result.state != LOGIN_ERROR && is_set(config->key)) {
            // From now on the server knows this miner by its own key
            nvs_config_set_string(NVS_CONFIG_BICOMON_KEY, "");
        }
    } else {
        copy_string(answer, "error", result.message, sizeof(result.message));
    }
    cJSON_Delete(answer);
    ESP_LOGI(TAG, "Login number request finished with status %d", result.status);

    pthread_mutex_lock(&login_lock);
    login = result;
    pthread_mutex_unlock(&login_lock);
}

void bicomon_upload_task(void *pvParameters)
{
    upload_task = xTaskGetCurrentTaskHandle();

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
            !same_string(config.device_key, new_config.device_key) || !same_string(config.bypass, new_config.bypass)) {
            retry_s = 0;
            last_status = 0;
        }
        free_config(&config);
        config = new_config;

        bool login_wanted = login_waiting();
        if (login_wanted && !is_set(config.device_key)) {
            create_device_key();
        } else if (login_wanted && is_set(config.url) && bicomon_login_share_get(share)) {
            request_login(&config, share);
            continue;
        }

        uint32_t total = bicomon_shares_total();
        if (total - next_share > BICOMON_MAX_SHARES) {
            next_share = total - BICOMON_MAX_SHARES;
        }

        bool waiting = retry_s > 0 && xTaskGetTickCount() - failed_at < pdMS_TO_TICKS(retry_s * 1000);
        if (!is_configured(&config) || waiting || !bicomon_shares_get(next_share, share)) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(login_wanted ? LOGIN_POLL_MS : POLL_MS));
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
