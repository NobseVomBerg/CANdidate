#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* "1.2.3" -> 0x00010203, 0 if malformed (parts must be 0..255, nothing after the patch) */
uint32_t version_parse(const char *s);
/* Version of the running image, from esp_app_get_description() */
uint32_t version_running(void);
const char *version_running_str(void);

#ifdef __cplusplus
}
#endif
