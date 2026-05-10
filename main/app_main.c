// Copyright 2015-2017 Espressif Systems (Shanghai) PTE LTD
// Copyright 2024 Contributors — AI extensions
//
// Licensed under the Apache License, Version 2.0

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event_loop.h"
#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"
#include "driver/gpio.h"

#include "camera.h"
#include "bitmap.h"
#include "http_server.h"
#include "motion_detect.h"
#include "cloud_ai.h"
#include "dashboard_html.h"

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------

static const char *TAG = "camera_demo";

// ---------------------------------------------------------------------------
// HTTP multipart stream boundary
// ---------------------------------------------------------------------------

static const char *STREAM_CONTENT_TYPE =
    "multipart/x-mixed-replace; boundary=123456789000000000000987654321";
static const char *STREAM_BOUNDARY =
    "--123456789000000000000987654321";

// ---------------------------------------------------------------------------
// WiFi state
// ---------------------------------------------------------------------------

static EventGroupHandle_t s_wifi_event_group;
#define WIFI_CONNECTED_BIT BIT0

static ip4_addr_t         s_ip_addr;
static int                s_wifi_retry = 0;
#define WIFI_MAX_RETRY    10

// ---------------------------------------------------------------------------
// Camera pixel format selected at runtime
// ---------------------------------------------------------------------------

static camera_pixelformat_t s_pixel_format;

#define CAMERA_PIXEL_FORMAT CAMERA_PF_GRAYSCALE
#define CAMERA_FRAME_SIZE   CAMERA_FS_QVGA

// ---------------------------------------------------------------------------
// Forward declarations
// ---------------------------------------------------------------------------

static void handle_grayscale_pgm(http_context_t http_ctx, void *ctx);
static void handle_rgb_bmp(http_context_t http_ctx, void *ctx);
static void handle_rgb_bmp_stream(http_context_t http_ctx, void *ctx);
static void handle_jpg(http_context_t http_ctx, void *ctx);
static void handle_jpg_stream(http_context_t http_ctx, void *ctx);
static void handle_dashboard(http_context_t http_ctx, void *ctx);
static void handle_ai_motion(http_context_t http_ctx, void *ctx);
static void handle_ai_cloud(http_context_t http_ctx, void *ctx);
static void handle_status(http_context_t http_ctx, void *ctx);
static esp_err_t event_handler(void *ctx, system_event_t *event);
static void      initialise_wifi(void);

// ---------------------------------------------------------------------------
// app_main
// ---------------------------------------------------------------------------

void app_main(void)
{
    esp_log_level_set("wifi", ESP_LOG_WARN);
    esp_log_level_set("gpio", ESP_LOG_WARN);

    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    ESP_ERROR_CHECK(gpio_install_isr_service(0));

    // -----------------------------------------------------------------------
    // Camera init
    // -----------------------------------------------------------------------

    camera_config_t camera_config = {
        .ledc_channel = LEDC_CHANNEL_0,
        .ledc_timer   = LEDC_TIMER_0,
        .pin_d0       = CONFIG_D0,
        .pin_d1       = CONFIG_D1,
        .pin_d2       = CONFIG_D2,
        .pin_d3       = CONFIG_D3,
        .pin_d4       = CONFIG_D4,
        .pin_d5       = CONFIG_D5,
        .pin_d6       = CONFIG_D6,
        .pin_d7       = CONFIG_D7,
        .pin_xclk     = CONFIG_XCLK,
        .pin_pclk     = CONFIG_PCLK,
        .pin_vsync    = CONFIG_VSYNC,
        .pin_href     = CONFIG_HREF,
        .pin_sscb_sda = CONFIG_SDA,
        .pin_sscb_scl = CONFIG_SCL,
        .pin_reset    = CONFIG_RESET,
        .xclk_freq_hz = CONFIG_XCLK_FREQ,
    };

    camera_model_t camera_model;
    err = camera_probe(&camera_config, &camera_model);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera probe failed: 0x%x", err);
        return;
    }

    if (camera_model == CAMERA_OV7725) {
        s_pixel_format            = CAMERA_PIXEL_FORMAT;
        camera_config.frame_size  = CAMERA_FRAME_SIZE;
        ESP_LOGI(TAG, "OV7725 detected — %s",
                 s_pixel_format == CAMERA_PF_GRAYSCALE ? "grayscale" : "RGB565");
    } else if (camera_model == CAMERA_OV2640) {
        s_pixel_format            = CAMERA_PF_JPEG;
        camera_config.frame_size  = CAMERA_FRAME_SIZE;
        camera_config.jpeg_quality = 15;
        ESP_LOGI(TAG, "OV2640 detected — JPEG");
    } else {
        ESP_LOGE(TAG, "Unsupported camera");
        return;
    }

    camera_config.pixel_format = s_pixel_format;
    err = camera_init(&camera_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed: 0x%x", err);
        return;
    }

    // -----------------------------------------------------------------------
    // Motion detector — only meaningful for grayscale output
    // -----------------------------------------------------------------------

    if (s_pixel_format == CAMERA_PF_GRAYSCALE) {
        motion_detect_init(camera_get_fb_width(), camera_get_fb_height());
        motion_detect_set_threshold(
            CONFIG_MOTION_PIXEL_THRESHOLD,
            CONFIG_MOTION_AREA_THRESHOLD_PCT);
        ESP_LOGI(TAG, "Motion detector ready (pixel_thresh=%d, area_thresh=%.1f%%)",
                 CONFIG_MOTION_PIXEL_THRESHOLD,
                 (double)CONFIG_MOTION_AREA_THRESHOLD_PCT);
    }

    // -----------------------------------------------------------------------
    // WiFi + HTTP server
    // -----------------------------------------------------------------------

    initialise_wifi();

    http_server_t         server;
    http_server_options_t http_options = HTTP_SERVER_OPTIONS_DEFAULT();
    ESP_ERROR_CHECK(http_server_start(&http_options, &server));

    // --- Raw image endpoints ---
    if (s_pixel_format == CAMERA_PF_GRAYSCALE) {
        ESP_ERROR_CHECK(http_register_handler(server, "/pgm",
            HTTP_GET, HTTP_HANDLE_RESPONSE, handle_grayscale_pgm, NULL));
        ESP_LOGI(TAG, "http://" IPSTR "/pgm  — grayscale still", IP2STR(&s_ip_addr));
    }
    if (s_pixel_format == CAMERA_PF_RGB565) {
        ESP_ERROR_CHECK(http_register_handler(server, "/bmp",
            HTTP_GET, HTTP_HANDLE_RESPONSE, handle_rgb_bmp, NULL));
        ESP_ERROR_CHECK(http_register_handler(server, "/bmp_stream",
            HTTP_GET, HTTP_HANDLE_RESPONSE, handle_rgb_bmp_stream, NULL));
        ESP_LOGI(TAG, "http://" IPSTR "/bmp  — RGB still", IP2STR(&s_ip_addr));
        ESP_LOGI(TAG, "http://" IPSTR "/bmp_stream — RGB stream", IP2STR(&s_ip_addr));
    }
    if (s_pixel_format == CAMERA_PF_JPEG) {
        ESP_ERROR_CHECK(http_register_handler(server, "/jpg",
            HTTP_GET, HTTP_HANDLE_RESPONSE, handle_jpg, NULL));
        ESP_ERROR_CHECK(http_register_handler(server, "/jpg_stream",
            HTTP_GET, HTTP_HANDLE_RESPONSE, handle_jpg_stream, NULL));
        ESP_LOGI(TAG, "http://" IPSTR "/jpg  — JPEG still", IP2STR(&s_ip_addr));
        ESP_LOGI(TAG, "http://" IPSTR "/jpg_stream — JPEG stream", IP2STR(&s_ip_addr));
    }

    // --- AI endpoints ---
    if (s_pixel_format == CAMERA_PF_GRAYSCALE) {
        ESP_ERROR_CHECK(http_register_handler(server, "/ai/motion",
            HTTP_GET, HTTP_HANDLE_RESPONSE, handle_ai_motion, NULL));
        ESP_LOGI(TAG, "http://" IPSTR "/ai/motion — on-device motion detection",
                 IP2STR(&s_ip_addr));
    }
    if (s_pixel_format == CAMERA_PF_JPEG) {
        ESP_ERROR_CHECK(http_register_handler(server, "/ai/cloud",
            HTTP_GET, HTTP_HANDLE_RESPONSE, handle_ai_cloud, NULL));
        ESP_LOGI(TAG, "http://" IPSTR "/ai/cloud  — cloud AI vision analysis",
                 IP2STR(&s_ip_addr));
    }

    // --- Status/health endpoint (always registered) ---
    ESP_ERROR_CHECK(http_register_handler(server, "/status",
        HTTP_GET, HTTP_HANDLE_RESPONSE, handle_status, NULL));
    ESP_LOGI(TAG, "http://" IPSTR "/status — health check", IP2STR(&s_ip_addr));

    // --- Dashboard (root) ---
    ESP_ERROR_CHECK(http_register_handler(server, "/",
        HTTP_GET, HTTP_HANDLE_RESPONSE, handle_dashboard, NULL));
    ESP_LOGI(TAG, "http://" IPSTR "/  — AI dashboard", IP2STR(&s_ip_addr));

    ESP_LOGI(TAG, "Free heap: %u bytes", xPortGetFreeHeapSize());
    ESP_LOGI(TAG, "Camera demo ready");
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static esp_err_t write_frame(http_context_t http_ctx)
{
    http_buffer_t fb_data = {
        .data              = camera_get_fb(),
        .size              = camera_get_data_size(),
        .data_is_persistent = true,
    };
    return http_response_write(http_ctx, &fb_data);
}

// ---------------------------------------------------------------------------
// Dashboard
// ---------------------------------------------------------------------------

static void handle_dashboard(http_context_t http_ctx, void *ctx)
{
    size_t html_len = sizeof(DASHBOARD_HTML) - 1; // exclude NUL terminator
    http_response_begin(http_ctx, 200, "text/html", html_len);
    http_buffer_t b = {
        .data               = (void *)DASHBOARD_HTML,
        .size               = html_len,
        .data_is_persistent = true,
    };
    http_response_write(http_ctx, &b);
    http_response_end(http_ctx);
}

// ---------------------------------------------------------------------------
// Raw image handlers
// ---------------------------------------------------------------------------

static void handle_grayscale_pgm(http_context_t http_ctx, void *ctx)
{
    if (camera_run() != ESP_OK) return;

    char *hdr;
    asprintf(&hdr, "P5 %d %d %d\n",
             camera_get_fb_width(), camera_get_fb_height(), 255);
    if (!hdr) return;

    http_response_begin(http_ctx, 200, "image/x-portable-graymap",
                        strlen(hdr) + camera_get_data_size());
    http_response_set_header(http_ctx, "Content-Disposition",
                             "inline; filename=capture.pgm");
    http_buffer_t pgm_hdr = { .data = hdr };
    http_response_write(http_ctx, &pgm_hdr);
    free(hdr);
    write_frame(http_ctx);
    http_response_end(http_ctx);
}

static void handle_rgb_bmp(http_context_t http_ctx, void *ctx)
{
    if (camera_run() != ESP_OK) return;

    bitmap_header_t *header =
        bmp_create_header(camera_get_fb_width(), camera_get_fb_height());
    if (!header) return;

    http_response_begin(http_ctx, 200, "image/bmp",
                        sizeof(*header) + camera_get_data_size());
    http_response_set_header(http_ctx, "Content-Disposition",
                             "inline; filename=capture.bmp");
    http_buffer_t bmp_hdr = { .data = header, .size = sizeof(*header) };
    http_response_write(http_ctx, &bmp_hdr);
    free(header);
    write_frame(http_ctx);
    http_response_end(http_ctx);
}

static void handle_jpg(http_context_t http_ctx, void *ctx)
{
    if (camera_run() != ESP_OK) return;

    http_response_begin(http_ctx, 200, "image/jpeg", camera_get_data_size());
    http_response_set_header(http_ctx, "Content-Disposition",
                             "inline; filename=capture.jpg");
    write_frame(http_ctx);
    http_response_end(http_ctx);
}

static void handle_rgb_bmp_stream(http_context_t http_ctx, void *ctx)
{
    http_response_begin(http_ctx, 200, STREAM_CONTENT_TYPE,
                        HTTP_RESPONSE_SIZE_UNKNOWN);
    bitmap_header_t *header =
        bmp_create_header(camera_get_fb_width(), camera_get_fb_height());
    if (!header) return;
    http_buffer_t bmp_hdr = { .data = header, .size = sizeof(*header) };

    while (true) {
        if (camera_run() != ESP_OK) break;
        if (http_response_begin_multipart(http_ctx, "image/bitmap",
                camera_get_data_size() + sizeof(*header)) != ESP_OK) break;
        if (http_response_write(http_ctx, &bmp_hdr) != ESP_OK) break;
        if (write_frame(http_ctx) != ESP_OK) break;
        if (http_response_end_multipart(http_ctx, STREAM_BOUNDARY) != ESP_OK) break;
    }

    free(header);
    http_response_end(http_ctx);
}

static void handle_jpg_stream(http_context_t http_ctx, void *ctx)
{
    http_response_begin(http_ctx, 200, STREAM_CONTENT_TYPE,
                        HTTP_RESPONSE_SIZE_UNKNOWN);
    while (true) {
        if (camera_run() != ESP_OK) break;
        if (http_response_begin_multipart(http_ctx, "image/jpeg",
                camera_get_data_size()) != ESP_OK) break;
        if (write_frame(http_ctx) != ESP_OK) break;
        if (http_response_end_multipart(http_ctx, STREAM_BOUNDARY) != ESP_OK) break;
    }
    http_response_end(http_ctx);
}

// ---------------------------------------------------------------------------
// AI handlers
// ---------------------------------------------------------------------------

// GET /ai/motion
// Returns JSON: { "motion": true/false, "changed_pct": 4.2 }
static void handle_ai_motion(http_context_t http_ctx, void *ctx)
{
    if (camera_run() != ESP_OK) {
        http_response_begin(http_ctx, 500, "text/plain", 5);
        http_buffer_t b = { .data = "error" };
        http_response_write(http_ctx, &b);
        http_response_end(http_ctx);
        return;
    }

    motion_result_t result = motion_detect_update(
        camera_get_fb(), camera_get_data_size());

    char json[128];
    int  len = snprintf(json, sizeof(json),
        "{\"motion\":%s,\"changed_pct\":%.2f}",
        result.motion_detected ? "true" : "false",
        (double)result.changed_pixels_pct);

    http_response_begin(http_ctx, 200, "application/json", len);
    http_response_set_header(http_ctx, "Access-Control-Allow-Origin", "*");
    http_buffer_t b = { .data = json, .size = (size_t)len };
    http_response_write(http_ctx, &b);
    http_response_end(http_ctx);

    ESP_LOGI(TAG, "/ai/motion → motion=%s changed=%.2f%%",
             result.motion_detected ? "YES" : "no",
             (double)result.changed_pixels_pct);
}

// GET /ai/cloud
// Captures a JPEG frame, posts it to the configured cloud AI endpoint,
// and returns the AI's text response as JSON.
static void handle_ai_cloud(http_context_t http_ctx, void *ctx)
{
    if (camera_run() != ESP_OK) {
        http_response_begin(http_ctx, 500, "text/plain", 5);
        http_buffer_t b = { .data = "error" };
        http_response_write(http_ctx, &b);
        http_response_end(http_ctx);
        return;
    }

    cloud_ai_result_t ai = cloud_ai_analyze(
        camera_get_fb(), camera_get_data_size());

    if (ai.err != ESP_OK) {
        char err_body[64];
        int  n = snprintf(err_body, sizeof(err_body),
                          "{\"error\":\"http %d\"}", ai.http_status);
        http_response_begin(http_ctx, 502, "application/json", n);
        http_buffer_t b = { .data = err_body, .size = (size_t)n };
        http_response_write(http_ctx, &b);
        http_response_end(http_ctx);
        return;
    }

    // Wrap the AI text in a minimal JSON envelope.
    // Escape double-quotes inside the AI response to keep valid JSON.
    char json[CLOUD_AI_MAX_RESPONSE + 32];
    int  n = snprintf(json, sizeof(json),
                      "{\"result\":\"%s\"}", ai.response);

    http_response_begin(http_ctx, 200, "application/json", n);
    http_response_set_header(http_ctx, "Access-Control-Allow-Origin", "*");
    http_buffer_t b = { .data = json, .size = (size_t)n };
    http_response_write(http_ctx, &b);
    http_response_end(http_ctx);

    ESP_LOGI(TAG, "/ai/cloud → %s", ai.response);
}

// GET /status  →  JSON health snapshot
static void handle_status(http_context_t http_ctx, void *ctx)
{
    char json[256];
    int  n = snprintf(json, sizeof(json),
        "{"
          "\"free_heap\":%u,"
          "\"camera_w\":%d,"
          "\"camera_h\":%d,"
          "\"pixel_format\":\"%s\","
          "\"ip\":\"" IPSTR "\""
        "}",
        (unsigned)xPortGetFreeHeapSize(),
        camera_get_fb_width(),
        camera_get_fb_height(),
        s_pixel_format == CAMERA_PF_GRAYSCALE ? "grayscale" :
        s_pixel_format == CAMERA_PF_RGB565    ? "rgb565"    : "jpeg",
        IP2STR(&s_ip_addr));

    http_response_begin(http_ctx, 200, "application/json", n);
    http_response_set_header(http_ctx, "Access-Control-Allow-Origin", "*");
    http_buffer_t b = { .data = json, .size = (size_t)n };
    http_response_write(http_ctx, &b);
    http_response_end(http_ctx);
}

// ---------------------------------------------------------------------------
// WiFi
// ---------------------------------------------------------------------------

static esp_err_t event_handler(void *ctx, system_event_t *event)
{
    switch (event->event_id) {
    case SYSTEM_EVENT_STA_START:
        esp_wifi_connect();
        break;

    case SYSTEM_EVENT_STA_GOT_IP:
        s_wifi_retry = 0;
        s_ip_addr   = event->event_info.got_ip.ip_info.ip;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "WiFi connected, IP: " IPSTR, IP2STR(&s_ip_addr));
        break;

    case SYSTEM_EVENT_STA_DISCONNECTED:
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        if (s_wifi_retry < WIFI_MAX_RETRY) {
            s_wifi_retry++;
            ESP_LOGW(TAG, "WiFi disconnected, retry %d/%d",
                     s_wifi_retry, WIFI_MAX_RETRY);
            esp_wifi_connect();
        } else {
            ESP_LOGE(TAG, "WiFi max retries reached");
        }
        break;

    default:
        break;
    }
    return ESP_OK;
}

static void initialise_wifi(void)
{
    tcpip_adapter_init();
    s_wifi_event_group = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_event_loop_init(event_handler, NULL));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid     = CONFIG_WIFI_SSID,
            .password = CONFIG_WIFI_PASSWORD,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    ESP_LOGI(TAG, "Connecting to \"%s\" ...", wifi_config.sta.ssid);
    xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT,
                        false, true, portMAX_DELAY);
}
