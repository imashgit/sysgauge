# SysGauge

**SysGauge** is a lightweight, always-on-top desktop gadget that displays analog donut gauges with numeric readouts for your system's most important metrics. CPU and memory are shown by default; GPU utilization, disk usage, swap, and CPU/GPU temperatures can be turned on from the gear-button settings screen.

It is designed to be much lighter than the standard system monitor application. The gadget is a small native C + X11 + Cairo binary that reads `/proc/stat` and `/proc/meminfo` directly (plus `statvfs`, DRM sysfs and hwmon where available), so it runs without a heavyweight runtime or background service, and keeps its resident memory around ~15 MB.

## Screenshot

![SysGauge with settings open](assets/sysgauge_settings.png)

*Default view (CPU/MEM) with the settings popup open. Each metric can be shown/hidden and reordered.*

## Demo

![SysGauge demo - configuring metrics in settings](assets/sysgauge_demo.gif)

Short demo: open settings with the gear button, turn metrics on/off, and reorder them — the gauges update live.

## Features

- **Lightweight**: small native binary (C / X11 / Cairo), low memory footprint (~15 MB RSS)
- **Configurable metrics**: default CPU + MEM; optionally GPU, DISK, SWAP, CTEMP (CPU temp) and GTEMP (GPU temp) — toggle and reorder any of them in the settings popup (gear button, top-right)
- **Analog + numeric**: black donut gauge with white arc fill and a numeric readout (temperatures show °C)
- **Load warning colors**: amber from 75%, red from 90%
- **Always on top**: override-redirect X11 window (oneko-style)
- **Resources integration**: double-click / `R` button / middle-click opens the Resources app
- **Toggle**: hide with the `×` button or `Esc`; bring it back via the app launcher (single-instance toggle)
- **Compact mode**: `−` button switches to a compact view with color-coded analog bars

## Installation and Build

### Linux

```bash
sudo apt install build-essential libcairo2-dev libx11-dev libxext-dev
gcc -O2 -Wall -Wextra -o sysgauge sysgauge.c $(pkg-config --cflags --libs cairo x11) -lm
DISPLAY=:0 ./sysgauge
```

### macOS

Install [XQuartz](https://www.xquartz.org/) (X11), then build and run with the X server display:

```bash
gcc -O2 -Wall -Wextra -o sysgauge sysgauge.c $(pkg-config --cflags --libs cairo x11) -lm
DISPLAY=:0 ./sysgauge
```

### Windows

Install an X server such as [VcXsrv](https://sourceforge.net/projects/vcxsrv/) or [Xming](https://sourceforge.net/projects/xming/), then build with MinGW (Cairo/X11):

```bash
gcc -O2 -Wall -Wextra -o sysgauge.exe sysgauge.c $(pkg-config --cflags --libs cairo x11) -lm
```

## Usage

- **Drag**: move the window
- **Gear button**: open settings — per-metric ON/OFF (show/hide) and ▲▼ reorder
- **Double-click / `R` button / middle-click**: open the Resources app
- **`Esc` / `×` button**: hide the gadget
- **`−` button**: toggle between normal and compact view (compact view shows color-coded analog bars for the enabled metrics)

Launch from your application menu or via the installed desktop entry. Relaunching while the gadget is already running toggles its visibility.

Available metrics (all optional except CPU/MEM defaults):

| Metric | Source |
|---|---|
| CPU | `/proc/stat` |
| MEM | `/proc/meminfo` (used / total shown as subtext) |
| GPU | `nvidia-smi`, else DRM sysfs `gpu_busy_percent` (AMD) |
| DISK | root filesystem usage via `statvfs` |
| SWAP | `/proc/meminfo` swap usage |
| CTEMP | CPU temperature (k10temp `Tctl` via hwmon) |
| GTEMP | GPU temperature (amdgpu `edge` via hwmon) |

Metrics that cannot be read on your machine show `N/A`.

## License

This project is licensed under the **PolyForm Noncommercial License 1.0.0**.

You are only permitted to use this software for **personal, non-commercial** purposes. **Commercial use is prohibited.**

See the [LICENSE](LICENSE) file for the full license text.

## Japanese version

See [README.ja.md](README.ja.md) for the Japanese version of this document.
