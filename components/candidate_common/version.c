#include "version.h"

#include <stdlib.h>

#include "esp_app_desc.h"

uint32_t version_parse(const char *s)
{
    uint32_t result = 0;

    if (s == NULL) {
        return 0;
    }
    for (int part = 0; part < 3; part++) {
        char *end;
        if (*s < '0' || *s > '9') {
            return 0;
        }
        unsigned long v = strtoul(s, &end, 10);
        if (v > 255) {
            return 0;
        }
        result = (result << 8) | (uint32_t)v;
        if (part < 2) {
            if (*end != '.') {
                return 0;
            }
            s = end + 1;
        } else if (*end != '\0') {
            return 0;
        }
    }
    return result;
}

const char *version_running_str(void)
{
    return esp_app_get_description()->version;
}

uint32_t version_running(void)
{
    return version_parse(version_running_str());
}
