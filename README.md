# cros-tablet-mode

Lightweight C daemon for 2-in-1 Chromebooks running Linux (tested on Lenovo IdeaPad Flex 5i Chromebook / `LILLIPUP` on Fedora KDE Plasma) that handles tablet-mode keyboard backlight toggling and, when firmware lacks a native switch, bridges `cros-ec-lid-angle` (IIO) to a virtual `SW_TABLET_MODE` `uinput` switch.

## Why This Exists
On 2-in-1 Chromebooks running Linux, the Embedded Controller (`cros_ec`) locks out the internal keyboard matrix past 180° but leaves keyboard backlight policy to the OS, and desktop environments like KDE Plasma do not turn off `chromeos::kbd_backlight` automatically when entering tablet mode. In addition, some UEFI builds omit `ACPI\GOOG0006` (`TBMC`) — for example `volteer` / `LILLIPUP` on MrChromebox UEFI `2609.3` (fixed in `2612.0` via [MrChromebox/firmware#1064](https://github.com/MrChromebox/firmware/issues/1064)) — leaving Wayland compositors without any `SW_TABLET_MODE` signal at all.

On startup, `cros-tablet-mode` automatically selects the right mode (logged to `journalctl` / `systemctl status`):

### 1. Native `SW_TABLET_MODE` mode (event-driven, backlight-only)
When an existing `/dev/input/event*` device with `EV_SW` / `SW_TABLET_MODE` is detected (e.g., `chromeos_tbmc` from `ACPI\GOOG0006`):
- Does **not** create a virtual `uinput` switch and does **not** poll IIO sensors (blocks in `poll()` at 0% CPU).
- Saves and turns off `chromeos::kbd_backlight` when entering tablet mode (leaving it off if it was already `0`), and restores it when exiting tablet mode or stopping the service.

### 2. Fallback IIO `uinput` bridge mode
When no native `SW_TABLET_MODE` device is present, polls `cros-ec-lid-angle` and `accel-base` every 300ms and:
- Ignores readings when the base is tilted sideways past ~45° (`abs(in_accel_x_raw) > 4100`, assuming `1g ≈ 8192`) to prevent gravity gimbal-lock spikes from triggering false tablet-mode transitions.
- Requires 4 consecutive agreeing samples (`1.2s`) to filter out transient spikes during fast movement.
- Emits `SW_TABLET_MODE = 1` via `/dev/uinput` when the hinge angle reaches `200°` (`THRESHOLD_ON`) and saves/turns off `chromeos::kbd_backlight`.
- Emits `SW_TABLET_MODE = 0` when folded back to `170°` or below (`THRESHOLD_OFF`) and restores the previous keyboard backlight level.

## Dependencies
- `gcc`, `make`, `pkg-config`
- `libevdev-devel` (Fedora) / `libevdev-dev` (Debian/Ubuntu)

## Build & Install

    sudo dnf install -y gcc make libevdev-devel
    make
    sudo make install

By default, the binary installs to `/usr/local/bin/cros-tablet-mode` (`PREFIX=/usr/local`) and the systemd unit installs to `/etc/systemd/system/cros-tablet-mode.service` (`UNITDIR=/etc/systemd/system`).

To install into a custom prefix (for example `/usr`):

    sudo make install PREFIX=/usr

Check service status (and which mode was selected):

    systemctl status cros-tablet-mode.service

## Configuration
Defaults are defined at the top of `cros-tablet-mode.c` and can be overridden at runtime via environment variables (invalid or out-of-range values log a warning and fall back to defaults). `LED_PATH` applies to both modes; the remaining variables apply to fallback IIO bridge mode only:

| Variable | Default | Range | Description |
| --- | --- | --- | --- |
| `LED_PATH` | `/sys/class/leds/chromeos::kbd_backlight/brightness` | path or `""` | Sysfs brightness path toggled on transitions (set empty to disable) |
| `THRESHOLD_ON` | `200` | `1–360` | Hinge angle (degrees) to enter tablet mode (`>=`; must be `> THRESHOLD_OFF`) |
| `THRESHOLD_OFF` | `170` | `0–359` | Hinge angle (degrees) to exit tablet mode (`<=`; must be `< THRESHOLD_ON`) |
| `POLL_INTERVAL_MS` | `300` | `10–60000` | Polling interval in milliseconds |
| `DEBOUNCE_SAMPLES` | `4` | `1–100` | Consecutive agreeing polls required (`4 * 300ms = 1.2s`) |
| `HINGE_G_LIMIT` | `4100` | `>= 1` | Max `abs(in_accel_x_raw)` before freezing transitions (~0.5g / ~45° tilt, assuming `1g ≈ 8192`) |

To override settings without rebuilding, create a systemd drop-in:

    sudo systemctl edit cros-tablet-mode.service

Add the variables you want to change (for example, adjusting thresholds or disabling backlight control with an empty `LED_PATH`), then restart the service:

```ini
[Service]
Environment=THRESHOLD_ON=210
Environment=HINGE_G_LIMIT=8200
Environment="LED_PATH="
```

    sudo systemctl restart cros-tablet-mode.service

## Uninstall

    sudo make uninstall

If you installed with a custom `PREFIX`, pass the same `PREFIX` when uninstalling:

    sudo make uninstall PREFIX=/usr
