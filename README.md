# cros-tablet-mode

Lightweight C daemon that bridges `cros-ec-lid-angle` (IIO) to a virtual `SW_TABLET_MODE` `uinput` switch on 2-in-1 Chromebooks running Linux (tested on Lenovo IdeaPad Flex 5i Chromebook / `LILLIPUP` on Fedora KDE Plasma).

## Why This Exists
On `volteer` (`LILLIPUP`) Chromebooks, the ChromeOS Embedded Controller (`cros_ec`) locks out the internal keyboard in firmware past 180° and reports the hinge angle via `/sys/bus/iio/devices/iio:device*/in_angl_raw`, but does not emit a standard Linux `EV_SW` / `SW_TABLET_MODE` event. Without `SW_TABLET_MODE`, Wayland compositors (like KWin) do not disable the touchpad, enable tablet-only auto-rotation, or trigger on-screen keyboard behaviors automatically.

This daemon polls `cros-ec-lid-angle` and `accel-base` every 300ms and:
- Ignores readings when the base is tilted sideways past ~45° (`abs(in_accel_x_raw) > 4100`) to prevent gravity gimbal-lock spikes from triggering false tablet-mode transitions.
- Requires 4 consecutive agreeing samples (`1.2s`) to filter out transient spikes during fast movement.
- Emits `SW_TABLET_MODE = 1` via `/dev/uinput` when the hinge angle reaches `200°` (`THRESHOLD_ON`) and saves/turns off `chromeos::kbd_backlight`.
- Emits `SW_TABLET_MODE = 0` when folded back below `170°` (`THRESHOLD_OFF`) and restores the previous keyboard backlight level.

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

Check service status:

    systemctl status cros-tablet-mode.service

## Configuration
Edit `THRESHOLD_ON` (`200`), `THRESHOLD_OFF` (`170`), `DEBOUNCE_SAMPLES` (`4`), `HINGE_G_LIMIT` (`4100`), or `LED_PATH` at the top of `cros-tablet-mode.c`, then rebuild and reinstall:

    make && sudo make install

## Uninstall

    sudo make uninstall

If you installed with a custom `PREFIX`, pass the same `PREFIX` when uninstalling:

    sudo make uninstall PREFIX=/usr
