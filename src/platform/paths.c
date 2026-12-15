#include "platform/paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define MAKE_DIR(p) _mkdir(p)
#define SEP "\\"
#else
#include <sys/stat.h>
#define MAKE_DIR(p) mkdir(p, 0755)
#define SEP "/"
#endif

int fw_user_config_dir(char* buf, int len) {
    if (len <= 0) return -1;
    buf[0] = '\0';
#ifdef _WIN32
    const char* base = getenv("APPDATA");
    if (!base || !base[0]) return -1;
    snprintf(buf, (size_t)len, "%s" SEP "Fernwire", base);
#else
    const char* xdg = getenv("XDG_CONFIG_HOME");
    const char* home = getenv("HOME");
    if (xdg && xdg[0])
        snprintf(buf, (size_t)len, "%s/fernwire", xdg);
    else if (home && home[0])
        snprintf(buf, (size_t)len, "%s/.config/fernwire", home);
    else
        return -1;
#endif
    MAKE_DIR(buf); // fine if it exists
    const size_t n = strlen(buf);
    if ((int)n + 2 > len) {
        buf[0] = '\0';
        return -1;
    }
    buf[n] = SEP[0];
    buf[n + 1] = '\0';
    return 0;
}
