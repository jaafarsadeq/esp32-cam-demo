#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    float changed_pixels_pct;  // 0.0–100.0: percentage of pixels that changed
    bool  motion_detected;     // true when area change exceeds configured threshold
} motion_result_t;

// Must be called once with the frame dimensions before any updates.
void motion_detect_init(int width, int height);

// Feed a new 8-bit grayscale frame; compares against the previous frame.
// The result is undefined until at least two frames have been fed.
motion_result_t motion_detect_update(const uint8_t *frame, size_t len);

// Tune sensitivity.  pixel_threshold: per-pixel absolute delta (0-255)
// treated as "changed".  area_threshold_pct: minimum fraction of changed
// pixels (0-100) that triggers motion_detected = true.
void motion_detect_set_threshold(uint8_t pixel_threshold,
                                 float   area_threshold_pct);

void motion_detect_deinit(void);
