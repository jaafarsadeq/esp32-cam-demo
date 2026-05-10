#include "cloud_ai.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include <stdlib.h>
#include <string.h>

static const char *TAG = "cloud_ai";

// --------------------------------------------------------------------------
// Minimal base64 encoder (RFC 4648, no line-wrapping)
// --------------------------------------------------------------------------

static const char B64_TABLE[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_encoded_len(size_t raw_len)
{
    return 4 * ((raw_len + 2) / 3) + 1; // +1 for NUL
}

static void b64_encode(const uint8_t *src, size_t src_len, char *dst)
{
    size_t i = 0, j = 0;
    for (; i + 2 < src_len; i += 3) {
        dst[j++] = B64_TABLE[src[i]         >> 2];
        dst[j++] = B64_TABLE[(src[i] & 0x03) << 4 | src[i+1] >> 4];
        dst[j++] = B64_TABLE[(src[i+1]& 0x0F)<< 2 | src[i+2] >> 6];
        dst[j++] = B64_TABLE[src[i+2] & 0x3F];
    }
    if (i < src_len) {
        dst[j++] = B64_TABLE[src[i] >> 2];
        if (i + 1 < src_len) {
            dst[j++] = B64_TABLE[(src[i] & 0x03) << 4 | src[i+1] >> 4];
            dst[j++] = B64_TABLE[(src[i+1]& 0x0F)<< 2];
        } else {
            dst[j++] = B64_TABLE[(src[i] & 0x03) << 4];
            dst[j++] = '=';
        }
        dst[j++] = '=';
    }
    dst[j] = '\0';
}

// --------------------------------------------------------------------------
// HTTP response accumulator
// --------------------------------------------------------------------------

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
} resp_buf_t;

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    resp_buf_t *rb = (resp_buf_t *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && rb) {
        size_t needed = rb->len + evt->data_len + 1;
        if (needed > rb->cap) {
            size_t new_cap = needed * 2;
            char  *tmp     = realloc(rb->buf, new_cap);
            if (!tmp) return ESP_FAIL;
            rb->buf = tmp;
            rb->cap = new_cap;
        }
        memcpy(rb->buf + rb->len, evt->data, evt->data_len);
        rb->len += evt->data_len;
        rb->buf[rb->len] = '\0';
    }
    return ESP_OK;
}

// --------------------------------------------------------------------------
// Minimal JSON string extractor: finds the first value for "content" key.
// Sufficient for OpenAI-compatible responses without pulling in a full parser.
// --------------------------------------------------------------------------

static void extract_json_content(const char *json, char *out, size_t out_len)
{
    if (!json || !out || out_len == 0) return;
    out[0] = '\0';

    const char *key = "\"content\"";
    const char *p   = strstr(json, key);
    if (!p) {
        // Fallback: return the whole body trimmed to fit.
        strncpy(out, json, out_len - 1);
        out[out_len - 1] = '\0';
        return;
    }
    p += strlen(key);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (*p == '"') {
        p++; // skip opening quote
        size_t i = 0;
        while (*p && *p != '"' && i < out_len - 1) {
            if (*p == '\\' && *(p+1)) { p++; } // skip escape prefix
            out[i++] = *p++;
        }
        out[i] = '\0';
    } else {
        strncpy(out, p, out_len - 1);
        out[out_len - 1] = '\0';
    }
}

// --------------------------------------------------------------------------
// Public API
// --------------------------------------------------------------------------

cloud_ai_result_t cloud_ai_analyze(const uint8_t *jpeg_data, size_t jpeg_len)
{
    cloud_ai_result_t result = { .err = ESP_FAIL, .http_status = 0 };

    // 1. Base64-encode the JPEG.
    size_t b64_len = b64_encoded_len(jpeg_len);
    char  *b64     = malloc(b64_len);
    if (!b64) {
        ESP_LOGE(TAG, "OOM allocating base64 buffer (%u bytes)", (unsigned)b64_len);
        result.err = ESP_ERR_NO_MEM;
        return result;
    }
    b64_encode(jpeg_data, jpeg_len, b64);

    // 2. Build JSON request body (OpenAI vision-compatible).
    //    Intentionally avoids dynamic string building beyond one snprintf.
    const char *prompt  = CONFIG_CLOUD_AI_PROMPT;
    const char *hdr_fmt =
        "{"
          "\"model\":\"" CONFIG_CLOUD_AI_MODEL "\","
          "\"max_tokens\":300,"
          "\"messages\":[{"
            "\"role\":\"user\","
            "\"content\":["
              "{\"type\":\"text\",\"text\":\"%s\"},"
              "{\"type\":\"image_url\","
               "\"image_url\":{\"url\":\"data:image/jpeg;base64,";
    const char *ftr = "\"}}]}]}";

    size_t body_len = strlen(hdr_fmt) + strlen(prompt)
                    + b64_len + strlen(ftr) + 4;
    char  *body     = malloc(body_len);
    if (!body) {
        ESP_LOGE(TAG, "OOM allocating request body");
        free(b64);
        result.err = ESP_ERR_NO_MEM;
        return result;
    }
    int written = snprintf(body, body_len, "%s%s%s%s", hdr_fmt, prompt, b64, ftr);
    free(b64);
    if (written <= 0 || (size_t)written >= body_len) {
        ESP_LOGE(TAG, "Request body truncated");
        free(body);
        return result;
    }

    // 3. HTTP POST to the configured endpoint.
    resp_buf_t rb = { .buf = malloc(512), .len = 0, .cap = 512 };
    if (!rb.buf) {
        free(body);
        result.err = ESP_ERR_NO_MEM;
        return result;
    }

    esp_http_client_config_t cfg = {
        .url            = CONFIG_CLOUD_AI_ENDPOINT,
        .method         = HTTP_METHOD_POST,
        .event_handler  = http_event_handler,
        .user_data      = &rb,
        .timeout_ms     = 15000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        ESP_LOGE(TAG, "Failed to init HTTP client");
        free(body);
        free(rb.buf);
        return result;
    }

    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Authorization",
                               "Bearer " CONFIG_CLOUD_AI_API_KEY);
    esp_http_client_set_post_field(client, body, written);

    esp_err_t err = esp_http_client_perform(client);
    result.http_status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    free(body);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP request failed: %s", esp_err_to_name(err));
        free(rb.buf);
        result.err = err;
        return result;
    }

    ESP_LOGI(TAG, "Cloud AI HTTP %d, response len=%u",
             result.http_status, (unsigned)rb.len);

    // 4. Extract the AI text from the JSON response.
    extract_json_content(rb.buf, result.response, sizeof(result.response));
    free(rb.buf);

    result.err = (result.http_status == 200) ? ESP_OK : ESP_FAIL;
    return result;
}
