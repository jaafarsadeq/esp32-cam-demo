#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

// Maximum length of the AI response text stored in cloud_ai_result_t.
#define CLOUD_AI_MAX_RESPONSE 1024

typedef struct {
    esp_err_t err;
    int       http_status;
    char      response[CLOUD_AI_MAX_RESPONSE];
} cloud_ai_result_t;

// Send a JPEG frame to the configured REST endpoint and return the response.
//
// The endpoint, API key, and prompt are taken from menuconfig at build time
// (CONFIG_CLOUD_AI_ENDPOINT, CONFIG_CLOUD_AI_API_KEY, CONFIG_CLOUD_AI_PROMPT).
//
// The frame is base64-encoded and included in a JSON body following the
// OpenAI-compatible vision API format, which is also accepted by Claude when
// using an appropriate gateway/proxy.
//
// Returns ESP_OK on success; the parsed AI text is in result.response.
cloud_ai_result_t cloud_ai_analyze(const uint8_t *jpeg_data, size_t jpeg_len);
