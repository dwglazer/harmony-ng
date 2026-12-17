/*
 * The LIRC IR backend (payload/source/ir_lirc.c, the generic-linux build's ir_i2s.h) driven
 * through FIFOs in place of /dev/lirc devices (HARMONY_LIRC_TX, HARMONY_LIRC_RX; the LIRC ioctls
 * fail with ENOTTY on a FIFO and are skipped):
 *
 * - transmit: the durations written for words and blobs (lead-in, joined words, the trailing space
 *   slept, not written), the port mask picking devices, long codes split into runs that end on a
 *   pulse, the blob checks of ir_i2s.c, no transmitter
 * - receive: a learn (the whole press, its timeout, a press during a send not kept), the capture
 *   mode (one event per press, the frame kept, nothing for our own sends), a learn while the
 *   capture mode is on (the press before the request is drained), no receiver, shutdown
 *
 * Built with AddressSanitizer by tests/suite.d/26-unit-tests-b.sh.
 */
#include "ir_i2s.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/lirc.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int g_failures;
#define CHECK(c, msg) do { if (c) printf("  PASS %s\n", msg); else { printf("  FAIL %s (line %d)\n", msg, __LINE__); g_failures++; } } while (0)

static char g_dir[256], g_tx0[300], g_tx1[300], g_rx[300];
static int g_tx0_fd = -1, g_tx1_fd = -1, g_rx_fd = -1;

static long long ms_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

static void msleep(int ms) {
    usleep((useconds_t)ms * 1000);
}

/* Everything a transmitter FIFO holds now */
static size_t tx_take(int fd, uint32_t *out, size_t max) {
    size_t n = 0;
    while (n < max) {
        ssize_t r = read(fd, out + n, (max - n) * sizeof(uint32_t));
        if (r <= 0) break;
        n += (size_t)r / sizeof(uint32_t);
    }
    return n;
}

static int values_eq(const uint32_t *got, size_t n, const uint32_t *want, size_t wn) {
    if (n != wn) {
        printf("    got %zu values, want %zu:", n, wn);
        for (size_t i = 0; i < n && i < 12; i++) printf(" %u", got[i]);
        printf("\n");
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        if (got[i] != want[i]) {
            printf("    value %zu: got %u, want %u\n", i, got[i], want[i]);
            return 0;
        }
    }
    return 1;
}

/* One press on the receiver, in one write() so the thread reads it whole */
static void rx_press(const uint32_t *t, size_t n) {
    uint32_t v[64];
    for (size_t i = 0; i < n; i++) v[i] = (i % 2 == 0 ? LIRC_MODE2_PULSE : LIRC_MODE2_SPACE) | t[i];
    if (write(g_rx_fd, v, n * sizeof(uint32_t)) != (ssize_t)(n * sizeof(uint32_t))) perror("rx write");
}

/* An NEC-like frame: 9 ms, 4.5 ms, then a few bits */
static const uint32_t FRAME[] = { 9000, 4500, 560, 560, 560, 1690, 560, 560, 560 };
#define FRAME_N (sizeof(FRAME) / sizeof(FRAME[0]))
static const char *FRAME_RAW = "F9470P2328S1194P230S230P230S69AP230S230P230S9C40";

/* ---- transmit ---- */

static void test_tx(void) {
    uint32_t got[2048];
    size_t n;

    printf("[-] transmit: words\n");
    /* lead-in space, two marks in a row, trailing space */
    uint16_t words[] = { 3000, 0x8000 | 9000, 0x8000 | 100, 4500, 0x8000 | 560, 2000, 1000 };
    long long t0 = ms_now();
    int rc = ir_i2s_blast_words(38000, 33, words, 7, 0);
    long long took = ms_now() - t0;
    n = tx_take(g_tx0_fd, got, 2048);
    uint32_t want1[] = { 9100, 4500, 560 };
    CHECK(rc == 0, "words are sent");
    CHECK(values_eq(got, n, want1, 3), "lead-in and trailing spaces are not written; marks in a row are joined");
    CHECK(took >= 3 + 3, "the call lasts the lead-in and the trailing space (3 ms each)");
    CHECK(tx_take(g_tx1_fd, got, 2048) == 3, "mask 0 sends on every device");

    printf("[-] transmit: port mask\n");
    uint16_t w2[] = { 0x8000 | 500, 500, 0x8000 | 600 };
    rc = ir_i2s_blast_words(38000, 33, w2, 3, IR_I2S_EMITTER_PORT1);
    CHECK(rc == 0 && tx_take(g_tx0_fd, got, 2048) == 0 && tx_take(g_tx1_fd, got, 2048) == 3,
          "bit 1 sends on the second device only");
    rc = ir_i2s_blast_words(38000, 33, w2, 3, IR_I2S_EMITTER_PORT2);
    CHECK(rc == 0 && tx_take(g_tx0_fd, got, 2048) == 3 && tx_take(g_tx1_fd, got, 2048) == 0,
          "a mask naming no device this host has sends on the first one");
    rc = ir_i2s_blast_words(38000, 33, w2, 3, IR_I2S_EMITTER_ALL);
    size_t a = tx_take(g_tx0_fd, got, 2048), b = tx_take(g_tx1_fd, got, 2048);
    CHECK(rc == 0 && a == 3 && b == 3, "all bits send on every device");

    printf("[-] transmit: a long code\n");
    static uint16_t lw[1201];
    for (int i = 0; i < 1201; i++) lw[i] = (uint16_t)((i % 2 == 0 ? 0x8000 : 0) | (100 + i));
    rc = ir_i2s_blast_words(38000, 33, lw, 1201, 1);
    n = tx_take(g_tx0_fd, got, 2048);
    int order_ok = n == 1199;   /* the two spaces between the runs are slept, not written */
    for (size_t i = 0, k = 0; order_ok && i < 1201; i++) {
        if (i == 511 || i == 1023) continue;   /* the spaces between the three runs */
        if (got[k++] != (uint32_t)(100 + i)) order_ok = 0;
    }
    CHECK(rc == 0 && order_ok, "1201 values go out in three runs of at most 511, each ending on a pulse");

    printf("[-] transmit: blobs\n");
    /* header: period 26316 ns (38 kHz), duty 33, lead-in 2000 us, start at 16, repeat at 30 */
    uint8_t blob[64] = {0};
    blob[1] = 0; blob[2] = 0; blob[3] = 0x66; blob[4] = 0xCC;
    blob[5] = 33;
    blob[6] = 0x07; blob[7] = 0xD0;           /* 2000 us lead-in */
    blob[10] = 0; blob[11] = 16;
    blob[12] = 0; blob[13] = 30;
    uint16_t seq[] = { 0x8000 | 9000, 4500, 0x8000 | 560, 30000 };
    blob[16] = 0; blob[17] = 4;
    for (int i = 0; i < 4; i++) { blob[18 + 2 * i] = (uint8_t)(seq[i] >> 8); blob[19 + 2 * i] = (uint8_t)seq[i]; }
    uint16_t rep[] = { 0x8000 | 9000, 2250, 0x8000 | 560, 32000 };   /* words hold up to 32767 us */
    blob[30] = 0; blob[31] = 4;
    for (int i = 0; i < 4; i++) { blob[32 + 2 * i] = (uint8_t)(rep[i] >> 8); blob[33 + 2 * i] = (uint8_t)rep[i]; }
    rc = ir_i2s_blast_blob(blob, 40, 1);
    n = tx_take(g_tx0_fd, got, 2048);
    uint32_t want_start[] = { 9000, 4500, 560 };
    CHECK(rc == 0 && values_eq(got, n, want_start, 3), "a blob's start sequence is sent");

    ir_i2s_part_t *p = NULL;
    CHECK(ir_i2s_part_encode(blob, 48, IR_BLOB_REPEAT, &p) == 0 && p, "the repeat part is encoded");
    ir_i2s_tx_t *tx = NULL;
    CHECK(ir_i2s_tx_begin(&tx, 1) == 0 && tx, "a TX session opens");
    t0 = ms_now();
    rc = ir_i2s_tx_queue(tx, p);
    took = ms_now() - t0;
    CHECK(rc == 0 && ir_i2s_tx_drain(tx) == 0, "a held frame is queued and drained");
    /* chained: the 2 ms lead-in and the trailing space less the lead-in (30 ms) are slept; a FIFO
     * takes the pulses at once (a real device returns once they are on air, 11.8 ms more) */
    CHECK(took >= 32 && took < 200, "a held frame lasts its lead-in and its trailing space");
    ir_i2s_tx_end(tx);
    ir_i2s_part_free(p);
    n = tx_take(g_tx0_fd, got, 2048);
    uint32_t want_rep[] = { 9000, 2250, 560 };
    CHECK(values_eq(got, n, want_rep, 3), "the repeat sequence is sent");
    CHECK(ir_i2s_part_encode(blob, 48, IR_BLOB_FINISH, &p) == -ENOENT && !p, "no finish sequence: -ENOENT");

    /* the blob checks of ir_i2s.c (tests/test_ir_blob.c) */
    uint8_t small[18] = {0};
    small[11] = 16;
    CHECK(ir_i2s_blast_blob(small, 15, 1) == -1, "a blob shorter than the header is refused");
    CHECK(ir_i2s_blast_blob(small, 16, 1) == -2, "a header-only blob is refused");
    CHECK(ir_i2s_blast_blob(small, 18, 1) == -2, "a blob with a count and no words is refused");
}

/* ---- receive ---- */

static pthread_mutex_t g_ev_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_events;
static char g_last_event[4096];

static void on_signal(const char *raw, uint32_t hz, void *user) {
    (void)hz;
    (void)user;
    pthread_mutex_lock(&g_ev_lock);
    g_events++;
    snprintf(g_last_event, sizeof(g_last_event), "%s", raw);
    pthread_mutex_unlock(&g_ev_lock);
}

static int events(void) {
    pthread_mutex_lock(&g_ev_lock);
    int n = g_events;
    pthread_mutex_unlock(&g_ev_lock);
    return n;
}

typedef struct {
    int delay_ms;
    const uint32_t *t;
    size_t n;
    int hold;   /* a send runs (ir_i2s_tx_hold) around the press */
} press_job_t;

static void *press_later(void *arg) {
    press_job_t *j = (press_job_t *)arg;
    msleep(j->delay_ms);
    if (j->hold) ir_i2s_tx_hold(1);
    rx_press(j->t, j->n);
    if (j->hold) {
        msleep(50);
        ir_i2s_tx_hold(0);
    }
    return NULL;
}

typedef struct {
    unsigned timeout_ms;
    int rc;
    char out[16384];
} learn_job_t;

static void *learn_thread(void *arg) {
    learn_job_t *j = (learn_job_t *)arg;
    j->rc = ir_i2s_capture_ms(j->out, sizeof(j->out), j->timeout_ms);
    return NULL;
}

static void test_rx(void) {
    char out[16384];
    pthread_t th;

    printf("[-] receive: learn\n");
    press_job_t pj = { 300, FRAME, FRAME_N, 0 };
    pthread_create(&th, NULL, press_later, &pj);
    long long t0 = ms_now();
    int rc = ir_i2s_capture_ms(out, sizeof(out), 3000);
    long long took = ms_now() - t0;
    pthread_join(th, NULL);
    CHECK(rc == 0, "a press is learned");
    CHECK(strcmp(out, FRAME_RAW) == 0, "the raw string has the press's durations, 38 kHz and a 40 ms gap");
    if (strcmp(out, FRAME_RAW) != 0) printf("    got %s\n", out);
    CHECK(took >= 300 + 200 && took < 1500, "the learn ends 200 ms after the press");

    /* two frames, 30 ms apart, the first as long as the second: both are kept */
    uint32_t two[FRAME_N * 2 + 1];
    memcpy(two, FRAME, sizeof(FRAME));
    two[FRAME_N] = 30000;
    memcpy(two + FRAME_N + 1, FRAME, sizeof(FRAME));
    press_job_t pj2 = { 200, two, FRAME_N * 2 + 1, 0 };
    pthread_create(&th, NULL, press_later, &pj2);
    rc = ir_i2s_capture_ms(out, sizeof(out), 3000);
    pthread_join(th, NULL);
    CHECK(rc == 0 && strcmp(out, "F9470P2328S1194P230S230P230S69AP230S230P230S7530P2328S1194P230S230P230S69AP230S230P230S7530") == 0,
          "a learn keeps every frame of the press, with the gap measured");
    if (rc != 0 || strncmp(out, "F9470P2328", 10) != 0) printf("    got rc %d %s\n", rc, out);

    t0 = ms_now();
    rc = ir_i2s_capture_ms(out, sizeof(out), 400);
    took = ms_now() - t0;
    CHECK(rc == -5 && strstr(out, "timeout"), "nothing pressed: -5 after the timeout");
    CHECK(took >= 400 && took < 1500, "the timeout is kept");

    press_job_t pj3 = { 100, FRAME, FRAME_N, 1 };
    pthread_create(&th, NULL, press_later, &pj3);
    rc = ir_i2s_capture_ms(out, sizeof(out), 800);
    pthread_join(th, NULL);
    CHECK(rc == -5 && strstr(out, "while IR was being sent"), "a press during a send is not learned, and the message says why");

    printf("[-] receive: capture mode\n");
    char err[160];
    rc = ir_i2s_capture_mode_set(1, on_signal, NULL, err, sizeof(err));
    CHECK(rc == 0 && ir_i2s_capture_mode_enabled(), "the capture mode turns on");
    msleep(100);
    rx_press(FRAME, FRAME_N);
    msleep(400);
    CHECK(events() == 1, "one press, one event");
    pthread_mutex_lock(&g_ev_lock);
    CHECK(strcmp(g_last_event, FRAME_RAW) == 0, "the event has the raw string");
    pthread_mutex_unlock(&g_ev_lock);

    /* three frames: the first complete frame after a gap is the event (the first may be cut) */
    uint32_t three[FRAME_N * 3 + 2];
    uint32_t cut[] = { 4000, 4500, 560, 560, 560, 1690, 560, 560, 560 };
    memcpy(three, cut, sizeof(cut));
    three[FRAME_N] = 25000;
    memcpy(three + FRAME_N + 1, FRAME, sizeof(FRAME));
    three[2 * FRAME_N + 1] = 25000;
    memcpy(three + 2 * FRAME_N + 2, FRAME, sizeof(FRAME));
    rx_press(three, FRAME_N * 3 + 2);
    msleep(400);
    pthread_mutex_lock(&g_ev_lock);
    CHECK(g_events == 2 && strcmp(g_last_event, "F9470P2328S1194P230S230P230S69AP230S230P230S61A8") == 0,
          "a press of three frames is one event: the second frame, with the measured gap");
    if (g_events != 2) printf("    events %d, last %s\n", g_events, g_last_event);
    pthread_mutex_unlock(&g_ev_lock);

    ir_i2s_tx_hold(1);
    rx_press(FRAME, FRAME_N);
    msleep(50);
    ir_i2s_tx_hold(0);
    rx_press(FRAME, FRAME_N);   /* within the 100 ms guard after the send */
    msleep(400);
    CHECK(events() == 2, "our own sends, and the guard after them, are not events");
    rx_press(FRAME, FRAME_N);
    msleep(400);
    CHECK(events() == 3, "a press after the guard is an event again");

    printf("[-] receive: a learn while the capture mode is on\n");
    learn_job_t lj = { 2000, 0, {0} };
    pthread_create(&th, NULL, learn_thread, &lj);
    msleep(400);   /* past the drain (150 ms quiet) */
    rx_press(FRAME, FRAME_N);
    pthread_join(th, NULL);
    CHECK(lj.rc == 0 && strcmp(lj.out, FRAME_RAW) == 0, "the press is learned");
    msleep(300);
    CHECK(events() == 3, "a learned press is not also an event");
    CHECK(ir_i2s_capture_mode_enabled(), "the capture mode stays on after the learn");
    rx_press(FRAME, FRAME_N);
    msleep(400);
    CHECK(events() == 4, "and goes on reporting presses");

    rc = ir_i2s_capture_mode_set(0, NULL, NULL, err, sizeof(err));
    CHECK(rc == 0 && !ir_i2s_capture_mode_enabled(), "the capture mode turns off");
    rx_press(FRAME, FRAME_N);
    msleep(300);
    CHECK(events() == 4, "no events while it is off");
    char drop[4096];
    while (read(g_rx_fd, drop, sizeof(drop)) > 0) {}   /* nobody read that press */
}

static void test_shutdown(void) {
    printf("[-] shutdown during a learn\n");
    learn_job_t lj = { 5000, 0, {0} };
    pthread_t th;
    pthread_create(&th, NULL, learn_thread, &lj);
    msleep(300);
    long long t0 = ms_now();
    ir_i2s_capture_shutdown();
    pthread_join(th, NULL);
    CHECK(lj.rc == -9, "the learn returns -9");
    CHECK(ms_now() - t0 < 1000, "at once");
    char out[256];
    CHECK(ir_i2s_capture_ms(out, sizeof(out), 500) == -9, "later learns are refused");
}

static int mkfifo_open(char *path, size_t len, const char *name, int flags) {
    snprintf(path, len, "%s/%s", g_dir, name);
    if (mkfifo(path, 0600) != 0) { perror(path); exit(1); }
    int fd = open(path, flags);
    if (fd < 0) { perror(path); exit(1); }
    return fd;
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    snprintf(g_dir, sizeof(g_dir), "/tmp/test_ir_lirc_XXXXXX");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); return 1; }

    printf("[-] no devices\n");
    unsetenv("HARMONY_LIRC_TX");
    setenv("HARMONY_LIRC_RX", "/nonexistent/lirc", 1);
    uint16_t w[] = { 0x8000 | 500 };
    if (access("/dev/lirc0", F_OK) != 0) {
        CHECK(ir_i2s_init() == -1, "init reports no transmitter");
        CHECK(ir_i2s_blast_words(38000, 33, w, 1, 0) == -3, "a send without a transmitter fails with -3");
    } else {
        printf("  SKIP this host has /dev/lirc0\n");
    }
    char out[256];
    CHECK(ir_i2s_capture_ms(out, sizeof(out), 500) == -2 && strstr(out, "/nonexistent/lirc"),
          "a learn without a receiver fails with -2 and names it");
    char err[160];
    CHECK(ir_i2s_capture_mode_set(1, on_signal, NULL, err, sizeof(err)) == -2 && !ir_i2s_capture_mode_enabled(),
          "the capture mode without a receiver fails with -2 and stays off");

    /* the transmitters are read by the test (non-blocking); the receiver is held open for writing */
    g_tx0_fd = mkfifo_open(g_tx0, sizeof(g_tx0), "tx0", O_RDONLY | O_NONBLOCK);
    g_tx1_fd = mkfifo_open(g_tx1, sizeof(g_tx1), "tx1", O_RDONLY | O_NONBLOCK);
    g_rx_fd = mkfifo_open(g_rx, sizeof(g_rx), "rx", O_RDWR | O_NONBLOCK);
    char tx_env[700];
    snprintf(tx_env, sizeof(tx_env), "%s,%s", g_tx0, g_tx1);
    setenv("HARMONY_LIRC_TX", tx_env, 1);
    setenv("HARMONY_LIRC_RX", g_rx, 1);
    CHECK(ir_i2s_init() == 0, "init finds the transmitters");

    test_tx();
    test_rx();
    test_shutdown();

    unlink(g_tx0);
    unlink(g_tx1);
    unlink(g_rx);
    rmdir(g_dir);
    if (g_failures) {
        printf("[-] test_ir_lirc: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("[+] test_ir_lirc: all checks passed\n");
    return 0;
}
