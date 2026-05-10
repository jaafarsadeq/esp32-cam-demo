#include "motion_detect.h"
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"

static const char *TAG = "motion_detect";

static uint8_t *s_prev_frame       = NULL;
static int      s_frame_pixels     = 0;
static uint8_t  s_pixel_threshold  = 20;   // default: delta > 20/255 = changed
static float    s_area_threshold   = 5.0f; // default: >5% changed pixels = motion

void motion_detect_init(int width, int height)
{
    motion_detect_deinit();
    s_frame_pixels = width * height;
    s_prev_frame   = malloc(s_frame_pixels);
    if (!s_prev_frame) {
        ESP_LOGE(TAG, "Failed to allocate prev-frame buffer (%d bytes)", s_frame_pixels);
        s_frame_pixels = 0;
        return;
    }
    memset(s_prev_frame, 0, s_frame_pixels);
    ESP_LOGI(TAG, "Initialized %dx%d motion detector", width, height);
}

void motion_detect_set_threshold(uint8_t pixel_threshold, float area_threshold_pct)
{
    s_pixel_threshold = pixel_threshold;
    s_area_threshold  = area_threshold_pct;
}

motion_result_t motion_detect_update(const uint8_t *frame, size_t len)
{
    motion_result_t result = {0};
    if (!s_prev_frame || !frame || s_frame_pixels == 0) {
        return result;
    }

    size_t compare_len = (len < (size_t)s_frame_pixels) ? len : (size_t)s_frame_pixels;
    size_t changed = 0;

    for (size_t i = 0; i < compare_len; i++) {
        int delta = (int)frame[i] - (int)s_prev_frame[i];
        if (delta < 0) delta = -delta;
        if ((uint8_t)delta > s_pixel_threshold) {
            changed++;
        }
    }

    memcpy(s_prev_frame, frame, compare_len);

    result.changed_pixels_pct = (100.0f * (float)changed) / (float)compare_len;
    result.motion_detected    = result.changed_pixels_pct >= s_area_threshold;
    return result;
}

void motion_detect_deinit(void)
{
    free(s_prev_frame);
    s_prev_frame   = NULL;
    s_frame_pixels = 0;
}
