# harmony-ng on a generic Linux board (Raspberry Pi)

harmony-ng can run on a Linux board with systemd instead of a Logitech Harmony Hub, for example a
Raspberry Pi with Raspberry Pi OS (64-bit) or Debian. It keeps activities, devices, IR, Bluetooth
(remotes and Bluetooth HID output), plugins, MQTT, Home Assistant and the web UI. Harmony RF remotes
are not supported: a Pi has no CC2544 radio, so `hub_rf` is not built.

Work in progress: tested on arm64 (in containers, and with the kernel's `rc-loopback` IR device and
BlueZ's virtual Bluetooth controllers); first hardware tests on a Raspberry Pi 3A+ are under way.

## What the operating system does instead

On this platform (`build/compile_all.sh generic-linux`, which defines `HARMONY_GENERIC_LINUX`, see
`payload/source/platform.h`) hub_daemon leaves these to the operating system:

| | Hub | Generic Linux |
|---|---|---|
| Wi-Fi, Ethernet, network settings | web UI (`network_manager.sh`, `wpa_cli`) | the OS (Raspberry Pi Imager, NetworkManager); the routes answer 501 |
| Hostname | set from the hub name | unchanged |
| Clock | SNTP in hub_daemon | the OS (systemd-timesyncd) |
| Updates | OTA (`update.sh`) | rebuild and run `install.sh` again; the update routes answer 501 |
| Factory reset, USB storage, kernel packages | Hub scripts | 501 |
| Reboot | `safe_reboot.sh` | `systemctl reboot` |
| hub_id | mfg partition (else the ath0 MAC) | the Wi-Fi adapter's MAC (else the default route's adapter) |
| IR | `/dev/i2s` | the kernel's LIRC devices (`/dev/lirc*`) |
| Bluetooth | CSR8811 over BCSP | the board's controller as `hci0`, over the HCI user channel |

`GET /api/system-info` reports `"platform": "generic-linux"` (`"hub"` on a Hub). The reporting routes
(`/api/network-status`, `/api/update-status`, `GET /api/usb-storage`) still answer.

## Build

On the board, or on any machine with a compiler for the board (64-bit Raspberry Pi OS: aarch64):

```sh
./build/compile_all.sh generic-linux                         # host gcc
CC=aarch64-linux-gnu-gcc ./build/compile_all.sh generic-linux  # cross compiler
```

The output is in `build/output/generic-linux`: `hub_daemon`, `hub_fetch`, `hub_btstack` and
`lib/libbearssl.so.0`. A Pi 3A+ has 512 MB of RAM: building on another machine is quicker.

The web UI is the same for every platform: take `www.tar.gz` from the release of the same version, or
build it (`android-app`: `npm ci && npm run build`, then `android-app/dist`).

## Install

Copy the repository's `build/generic-linux` folder and the build output to the board, then:

```sh
sudo sh build/generic-linux/install.sh --www www.tar.gz
```

It installs the programs into `/data/harmony/bin` (the Hub's layout, which every path in hub_daemon
uses), the web UI into `/cache/www`, and two services:

- `hub_daemon.service`: the web UI and the API on port 8089 (`http://<hostname>.local:8089/`)
- `hub_btstack.service`: Bluetooth. It stops and disables BlueZ's `bluetooth.service`: hub_btstack
  uses the controller (`hci0`) itself. The web UI's Bluetooth switch still works (the service waits
  while Bluetooth is off). `install.sh --uninstall` removes both; then `systemctl enable --now bluetooth`
  gives the controller back to BlueZ.

It also installs `wget` when missing (plugin downloads use it). Settings stay in `/data/harmony` across
installs and an uninstall. Logs: `journalctl -u hub_daemon -u hub_btstack`, and `/tmp/hub-btstack.log`.

## Raspberry Pi wiring

IR uses the kernel's own drivers. In `/boot/firmware/config.txt`, then reboot:

```
dtoverlay=pwm-ir-tx,gpio_pin=18   # IR LED driver (e.g. a transistor module) on GPIO18
dtoverlay=gpio-ir,gpio_pin=17     # 38 kHz IR receiver on GPIO17
dtparam=audio=off                 # GPIO18's PWM is shared with the analog audio output
```

The transmitter and the receiver are found by what they can do. With more than one, name them:
`HARMONY_LIRC_TX=/dev/lirc0,/dev/lirc2` (in IR port order) and `HARMONY_LIRC_RX=/dev/lirc1` in
`hub_daemon.service` (`Environment=`).

A Pi 3, 3A+, 4 or 5 has Bluetooth on board. On a Pi 3 or 3A+ Wi-Fi and Bluetooth share one antenna:
use 5 GHz Wi-Fi where you can.
