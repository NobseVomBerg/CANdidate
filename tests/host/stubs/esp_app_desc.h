/* Minimal stub of the ESP-IDF header: only what components/candidate_common/version.c uses. */
#pragma once

typedef struct {
    char version[32];
} esp_app_desc_t;

const esp_app_desc_t *esp_app_get_description(void);
