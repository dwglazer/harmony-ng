#ifndef HARMONY_PLATFORM_H
#define HARMONY_PLATFORM_H

/* What differs between the Harmony Hub and a generic Linux board (the generic-linux build of
 * compile_all.sh, which defines HARMONY_GENERIC_LINUX).
 *
 * On a generic board the operating system owns the network (Wi-Fi, Ethernet, the hostname), the
 * clock and the software updates: hub_daemon leaves them alone, and the API routes that would
 * change them answer 501. Everything else (activities, devices, IR, Bluetooth, plugins, the web
 * UI) is the same. Header only, so that no build list needs another source file. */

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifdef HARMONY_GENERIC_LINUX
#define PLATFORM_GENERIC 1
#define PLATFORM_NAME "generic-linux"
#else
#define PLATFORM_GENERIC 0
#define PLATFORM_NAME "hub"
#endif

#ifndef PLATFORM_SYS_NET
#define PLATFORM_SYS_NET "/sys/class/net"
#endif

/* The built-in Wi-Fi interface, into out: ath0 on the Hub. On a generic board the first wireless
 * interface in sysdir (by name, so wlan0 before wlan1), else the first real adapter other than lo,
 * else "wlan0". Its MAC is the hub_id when there is no mfg partition. Returns out. */
static inline const char *platform_wifi_iface_in(const char *sysdir, char *out, size_t out_len) {
    if (!PLATFORM_GENERIC) {
        snprintf(out, out_len, "ath0");
        return out;
    }
    char best_wifi[32] = "", best_any[32] = "";
    DIR *d = opendir(sysdir);
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            const char *n = de->d_name;
            size_t nlen = strlen(n);
            if (n[0] == '.' || strcmp(n, "lo") == 0 || nlen >= sizeof(best_wifi)) continue;
            char p[300];
            struct stat st;
            snprintf(p, sizeof(p), "%s/%s/wireless", sysdir, n);
            if (stat(p, &st) == 0) {
                if (!best_wifi[0] || strcmp(n, best_wifi) < 0) memcpy(best_wifi, n, nlen + 1);
                continue;
            }
            snprintf(p, sizeof(p), "%s/%s/device", sysdir, n); /* a real adapter, not a bridge or a veth */
            if (stat(p, &st) == 0 && (!best_any[0] || strcmp(n, best_any) < 0))
                memcpy(best_any, n, nlen + 1);
        }
        closedir(d);
    }
    snprintf(out, out_len, "%s", best_wifi[0] ? best_wifi : best_any[0] ? best_any : "wlan0");
    return out;
}

static inline const char *platform_wifi_iface(char *out, size_t out_len) {
    return platform_wifi_iface_in(PLATFORM_SYS_NET, out, out_len);
}

/* An API route that changes what the operating system owns on a generic board: 1 there (the
 * caller answers 501), always 0 on the Hub. GET /api/network-status, /api/usb-storage and
 * /api/update-status stay: they only report. */
static inline int platform_route_unavailable(const char *method, const char *path) {
    if (!PLATFORM_GENERIC) return 0;
    static const char *const any_method[] = {
        "/api/wifi-scan", "/api/wifi-test", "/api/wifi-forget", "/api/wifi-country", "/api/wifi-save", "/wifi",
        "/api/ethernet-save", "/ethernet",   /* network_manager.sh */
        "/api/kernel-packages",              /* the Hub's kernel modules */
        "/api/update-check", "/api/update-check-state", "/api/update-channel", "/api/update-dev-builds",
        "/api/update-apply",                 /* update.sh: Hub firmware */
        NULL
    };
    for (int i = 0; any_method[i]; i++) {
        if (strcmp(path, any_method[i]) == 0) return 1;
    }
    /* scan, setup or disable of a USB disk: usb_storage.sh moves the Hub's flash data to it */
    if (strcmp(path, "/api/usb-storage") == 0 && strcmp(method, "GET") != 0) return 1;
    return 0;
}

#endif /* HARMONY_PLATFORM_H */
