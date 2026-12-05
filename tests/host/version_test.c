/* Host test of version_parse(): returns 0 if all cases pass, prints the failing case otherwise. */
#include <stdint.h>
#include <stdio.h>

#include "esp_app_desc.h"
#include "version.h"

/* version.c needs it for version_running_str(); not used by the cases below */
const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t desc = {.version = "0.3.0"};
    return &desc;
}

static int failures;

static void check(const char *s, uint32_t want)
{
    uint32_t got = version_parse(s);
    if (got != want) {
        printf("FAIL version_parse(%s%s%s): got 0x%06lx, want 0x%06lx\n", s ? "\"" : "", s ? s : "NULL", s ? "\"" : "",
               (unsigned long)got, (unsigned long)want);
        failures++;
    }
}

int main(void)
{
    check("0.3.0", 0x000300);
    check("1.2.3", 0x010203);
    check("255.255.255", 0xFFFFFF);
    check("0.0.0", 0);

    check("256.0.0", 0);
    check("1.256.0", 0);
    check("1.2", 0);
    check("1.2.3.4", 0);
    check("", 0);
    check(NULL, 0);
    check("a.b.c", 0);
    check("1..2", 0);
    check("1.2.3-dirty", 0);
    check(" 1.2.3", 0);
    check("1.-2.3", 0);

    check("0.3.0", 0x000300);  /* version_running() path: same parser */
    if (version_running() != 0x000300) {
        printf("FAIL version_running()\n");
        failures++;
    }
    return failures == 0 ? 0 : 1;
}
