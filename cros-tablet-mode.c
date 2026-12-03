#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <glob.h>
#include <libevdev/libevdev-uinput.h>
#include <libevdev/libevdev.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define THRESHOLD_ON      200
#define THRESHOLD_OFF     170
#define POLL_INTERVAL_MS  300
#define DEBOUNCE_SAMPLES  4      /* 4 * 300ms = 1.2s steady agreement */
#define HINGE_G_LIMIT     4100   /* ~0.5g (~45 deg side tilt) on accel-base (1g ~= 8192) */
#define LED_PATH "/sys/class/leds/chromeos::kbd_backlight/brightness"

static volatile sig_atomic_t running = 1;

static void handle_signal(int sig) {
    (void)sig;
    running = 0;
}

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static int getenv_int(const char *name, int fallback, int min_val, int max_val) {
    const char *val = getenv(name);
    if (!val || !*val) return fallback;
    errno = 0;
    char *end = NULL;
    long parsed = strtol(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0' || parsed < min_val || parsed > max_val) {
        fprintf(stderr, "Invalid %s='%s', using default %d\n", name, val, fallback);
        return fallback;
    }
    return (int)parsed;
}

static int find_iio_devices(char *angle_out, size_t angle_len, char *base_x_out, size_t base_len) {
    glob_t g;
    int found_angle = 0, found_base = 0;
    if (glob("/sys/bus/iio/devices/iio:device*/name", 0, NULL, &g) != 0) return -1;

    for (size_t i = 0; i < g.gl_pathc && !(found_angle && found_base); i++) {
        FILE *f = fopen(g.gl_pathv[i], "r");
        if (!f) continue;
        char name[64] = {0};
        if (fgets(name, sizeof(name), f)) {
            name[strcspn(name, "\r\n")] = 0;
            char dir[256];
            snprintf(dir, sizeof(dir), "%s", g.gl_pathv[i]);
            char *slash = strrchr(dir, '/');
            if (slash) *slash = 0;

            if (strcmp(name, "cros-ec-lid-angle") == 0 && !found_angle) {
                snprintf(angle_out, angle_len, "%s/in_angl_raw", dir);
                found_angle = 1;
            } else if (strcmp(name, "cros-ec-accel") == 0 && !found_base) {
                char lbl_path[300];
                snprintf(lbl_path, sizeof(lbl_path), "%s/label", dir);
                FILE *lf = fopen(lbl_path, "r");
                if (lf) {
                    char lbl[32] = {0};
                    if (fgets(lbl, sizeof(lbl), lf)) {
                        lbl[strcspn(lbl, "\r\n")] = 0;
                        if (strcmp(lbl, "accel-base") == 0) {
                            snprintf(base_x_out, base_len, "%s/in_accel_x_raw", dir);
                            found_base = 1;
                        }
                    }
                    fclose(lf);
                }
            }
        }
        fclose(f);
    }
    globfree(&g);
    return (found_angle && found_base) ? 0 : -1;
}

static int read_int(const char *path, int *out) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int val = 0;
    int ok = (fscanf(f, "%d", &val) == 1);
    fclose(f);
    if (!ok) return -1;
    *out = val;
    return 0;
}

static void write_int(const char *path, int val) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%d\n", val);
    fclose(f);
}

int main(void) {
    int threshold_on = getenv_int("THRESHOLD_ON", THRESHOLD_ON, 1, 360);
    int threshold_off = getenv_int("THRESHOLD_OFF", THRESHOLD_OFF, 0, 359);
    int poll_interval_ms = getenv_int("POLL_INTERVAL_MS", POLL_INTERVAL_MS, 10, 60000);
    int debounce_samples = getenv_int("DEBOUNCE_SAMPLES", DEBOUNCE_SAMPLES, 1, 100);
    int hinge_g_limit = getenv_int("HINGE_G_LIMIT", HINGE_G_LIMIT, 1, INT_MAX);
    const char *led_path = getenv("LED_PATH");
    if (!led_path) led_path = LED_PATH;

    if (threshold_off >= threshold_on) {
        fprintf(stderr, "Invalid thresholds (THRESHOLD_OFF=%d >= THRESHOLD_ON=%d), using defaults\n",
                threshold_off, threshold_on);
        threshold_on = THRESHOLD_ON;
        threshold_off = THRESHOLD_OFF;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    char angle_path[512] = {0};
    char base_x_path[512] = {0};
    if (find_iio_devices(angle_path, sizeof(angle_path), base_x_path, sizeof(base_x_path)) != 0) {
        fprintf(stderr, "Required IIO devices (cros-ec-lid-angle / accel-base) not found\n");
        return 1;
    }

    struct libevdev *dev = libevdev_new();
    if (!dev) {
        fprintf(stderr, "Failed to allocate libevdev device\n");
        return 1;
    }
    libevdev_set_name(dev, "cros-ec-virtual-tablet-switch");
    libevdev_set_id_bustype(dev, BUS_VIRTUAL);
    libevdev_enable_event_type(dev, EV_SW);
    libevdev_enable_event_code(dev, EV_SW, SW_TABLET_MODE, NULL);

    struct libevdev_uinput *uidev = NULL;
    int rc = libevdev_uinput_create_from_device(dev, LIBEVDEV_UINPUT_OPEN_MANAGED, &uidev);
    if (rc != 0) {
        fprintf(stderr, "uinput create failed: %s\n", strerror(-rc));
        libevdev_free(dev);
        return 1;
    }

    int tablet = 0;
    int debounce_count = 0;
    int saved_led = 0;

    while (running) {
        int ax = 0;
        if (read_int(base_x_path, &ax) != 0 || abs(ax) > hinge_g_limit) {
            debounce_count = 0;
            sleep_ms(poll_interval_ms);
            continue;
        }

        int angle = 0;
        if (read_int(angle_path, &angle) == 0 && angle >= 0) {
            if (!tablet) {
                if (angle >= threshold_on) {
                    if (++debounce_count >= debounce_samples) {
                        tablet = 1;
                        debounce_count = 0;
                        int cur = 0;
                        if (*led_path && read_int(led_path, &cur) == 0 && cur >= 0) {
                            saved_led = cur;
                            if (saved_led > 0) write_int(led_path, 0);
                        } else {
                            saved_led = 0;
                        }
                        libevdev_uinput_write_event(uidev, EV_SW, SW_TABLET_MODE, 1);
                        libevdev_uinput_write_event(uidev, EV_SYN, SYN_REPORT, 0);
                    }
                } else {
                    debounce_count = 0;
                }
            } else {
                if (angle <= threshold_off) {
                    if (++debounce_count >= debounce_samples) {
                        tablet = 0;
                        debounce_count = 0;
                        if (*led_path && saved_led > 0) write_int(led_path, saved_led);
                        libevdev_uinput_write_event(uidev, EV_SW, SW_TABLET_MODE, 0);
                        libevdev_uinput_write_event(uidev, EV_SYN, SYN_REPORT, 0);
                    }
                } else {
                    debounce_count = 0;
                }
            }
        } else {
            debounce_count = 0;
        }
        sleep_ms(poll_interval_ms);
    }

    if (tablet && *led_path && saved_led > 0) {
        write_int(led_path, saved_led);
    }
    libevdev_uinput_destroy(uidev);
    libevdev_free(dev);
    return 0;
}
