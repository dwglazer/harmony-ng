/* platform.h, built twice: as the Hub (no flag) and as a generic Linux board
 * (-DHARMONY_GENERIC_LINUX). On the Hub nothing changes: ath0, every route served. On a generic
 * board: the Wi-Fi interface is found in a fake /sys/class/net, and the routes that change the
 * network, the updates or a USB disk answer 501 while the ones that only report stay. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "platform.h"

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { printf("[-] FAIL: " __VA_ARGS__); printf("\n"); s_fail = 1; } else { printf("  ok  " __VA_ARGS__); printf("\n"); } } while (0)

static char s_root[64];

static void mk(const char *rel) {
    char p[256], cmd[300];
    snprintf(p, sizeof(p), "%s/%s", s_root, rel);
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s'", p);
    if (system(cmd) != 0) printf("mkdir failed: %s\n", p);
}

static const char *iface(void) {
    static char out[32];
    return platform_wifi_iface_in(s_root, out, sizeof(out));
}

int main(void) {
    snprintf(s_root, sizeof(s_root), "/tmp/hng_platform_test_%d", (int)getpid());
    mk("lo");
    printf("[-] platform %s\n", PLATFORM_NAME);

    if (!PLATFORM_GENERIC) {
        CHECK(strcmp(iface(), "ath0") == 0, "the Wi-Fi interface is ath0");
        CHECK(!platform_route_unavailable("POST", "/api/wifi-save") && !platform_route_unavailable("POST", "/api/update-apply") &&
              !platform_route_unavailable("POST", "/api/usb-storage"), "every route is served");
    } else {
        CHECK(strcmp(iface(), "wlan0") == 0, "no adapter at all: wlan0");
        mk("docker0");    /* a bridge: no device link */
        mk("eth0/device");
        CHECK(strcmp(iface(), "eth0") == 0, "no wireless adapter: the first real one (%s)", iface());
        mk("wlan1/wireless");
        mk("wlan1/device");
        mk("wlan0/wireless");
        mk("wlan0/device");
        CHECK(strcmp(iface(), "wlan0") == 0, "the first wireless adapter by name (%s)", iface());
        char small[4];
        platform_wifi_iface_in(s_root, small, sizeof(small));
        CHECK(strcmp(small, "wla") == 0, "a short buffer gets a cut, terminated name");

        const char *off[][2] = {
            {"GET", "/api/wifi-scan"}, {"POST", "/api/wifi-test"}, {"POST", "/api/wifi-forget"},
            {"POST", "/api/wifi-country"}, {"POST", "/api/wifi-save"}, {"POST", "/wifi"},
            {"POST", "/api/ethernet-save"}, {"POST", "/ethernet"}, {"GET", "/api/kernel-packages"},
            {"POST", "/api/kernel-packages"}, {"GET", "/api/update-check"}, {"POST", "/api/update-apply"},
            {"POST", "/api/update-channel"}, {"GET", "/api/update-dev-builds"}, {"POST", "/api/usb-storage"},
        };
        int n_off = 0;
        for (size_t i = 0; i < sizeof(off) / sizeof(off[0]); i++) n_off += platform_route_unavailable(off[i][0], off[i][1]);
        CHECK(n_off == (int)(sizeof(off) / sizeof(off[0])), "network, update and USB disk changes answer 501 (%d)", n_off);
        CHECK(!platform_route_unavailable("GET", "/api/network-status") && !platform_route_unavailable("GET", "/api/usb-storage") &&
              !platform_route_unavailable("GET", "/api/update-status"), "the routes that only report stay");
        CHECK(!platform_route_unavailable("POST", "/api/ir-send") && !platform_route_unavailable("GET", "/api/status") &&
              !platform_route_unavailable("POST", "/api/wifi-save/x"), "other routes stay, matched exactly");
    }

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", s_root);
    if (system(cmd) != 0) printf("cleanup failed\n");
    if (s_fail) {
        printf("[-] test_platform (%s): FAILED\n", PLATFORM_NAME);
        return 1;
    }
    printf("[-] test_platform (%s): all checks passed\n", PLATFORM_NAME);
    return 0;
}
