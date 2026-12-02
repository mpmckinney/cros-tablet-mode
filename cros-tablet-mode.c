#include <fcntl.h>
#include <glob.h>
#include <libevdev/libevdev-uinput.h>
#include <libevdev/libevdev.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define THRESHOLD_ON      200
#define THRESHOLD_OFF     170
#define DEBOUNCE_SAMPLES  4      /* 4 * 300ms = 1.2s steady agreement */
#define HINGE_G_LIMIT     4100   /* ~0.5g (~45 deg side tilt) on accel-base */
#define LED_PATH "/sys/class/leds/chromeos::kbd_backlight/brightness"

static int find_iio_devices(char *angle_out, size_t angle_len, char *base_x_out, size_t base_len) {
    glob_t g;
    int found_angle = 0, found_base = 0;
    if (glob("/sys/bus/iio/devices/iio:device*/name", 0, NULL, &g) != 0) return -1;

    for (size_t i = 0; i < g.gl_pathc; i++) {
        FILE *f = fopen(g.gl_pathv[i], "r");
        if (!f) continue;
        char name[64] = {0};
        if (fgets(name, sizeof(name), f)) {
            name[strcspn(name, "\r\n")] = 0;
            char dir[256];
            snprintf(dir, sizeof(dir), "%s", g.gl_pathv[i]);
            char *slash = strrchr(dir, '/');
            if (slash) *slash = 0;

            if (strcmp(name, "cros-ec-lid-angle") == 0) {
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

static int read_int(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int val = -1;
    if (fscanf(f, "%d", &val) != 1) val = -1;
    fclose(f);
    return val;
}

static void write_int(const char *path, int val) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%d\n", val);
    fclose(f);
}

int main(void) {
    char angle_path[512] = {0};
    char base_x_path[512] = {0};
    if (find_iio_devices(angle_path, sizeof(angle_path), base_x_path, sizeof(base_x_path)) != 0) {
        fprintf(stderr, "Required IIO devices (cros-ec-lid-angle / accel-base) not found\n");
        return 1;
    }

    struct libevdev *dev = libevdev_new();
    libevdev_set_name(dev, "cros-ec-virtual-tablet-switch");
    libevdev_set_id_bustype(dev, BUS_VIRTUAL);
    libevdev_enable_event_type(dev, EV_SW);
    libevdev_enable_event_code(dev, EV_SW, SW_TABLET_MODE, NULL);

    struct libevdev_uinput *uidev;
    if (libevdev_uinput_create_from_device(dev, LIBEVDEV_UINPUT_OPEN_MANAGED, &uidev) != 0) {
        perror("uinput create");
        return 1;
    }

    int tablet = 0;
    int debounce_count = 0;
    int saved_led = read_int(LED_PATH);
    if (saved_led <= 0) saved_led = 50;

    while (1) {
        int ax = read_int(base_x_path);
        if (abs(ax) > HINGE_G_LIMIT) {
            debounce_count = 0;
            usleep(300000);
            continue;
        }

        int angle = read_int(angle_path);
        if (angle >= 0) {
            if (!tablet) {
                if (angle >= THRESHOLD_ON) {
                    if (++debounce_count >= DEBOUNCE_SAMPLES) {
                        tablet = 1;
                        debounce_count = 0;
                        int cur = read_int(LED_PATH);
                        if (cur > 0) saved_led = cur;
                        write_int(LED_PATH, 0);
                        libevdev_uinput_write_event(uidev, EV_SW, SW_TABLET_MODE, 1);
                        libevdev_uinput_write_event(uidev, EV_SYN, SYN_REPORT, 0);
                    }
                } else {
                    debounce_count = 0;
                }
            } else {
                if (angle <= THRESHOLD_OFF) {
                    if (++debounce_count >= DEBOUNCE_SAMPLES) {
                        tablet = 0;
                        debounce_count = 0;
                        write_int(LED_PATH, saved_led);
                        libevdev_uinput_write_event(uidev, EV_SW, SW_TABLET_MODE, 0);
                        libevdev_uinput_write_event(uidev, EV_SYN, SYN_REPORT, 0);
                    }
                } else {
                    debounce_count = 0;
                }
            }
        }
        usleep(300000);
    }
    return 0;
}
