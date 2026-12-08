# SysGauge

**SysGauge** is a lightweight, always-on-top desktop gadget that displays SpaceX-style analog donut gauges with numeric readouts for your system's most important metrics — CPU and memory.

It is designed to be much lighter than the standard GNOME **Resources** / **System Monitor** application. The gadget is a small native C + X11 + Cairo binary that reads `/proc/stat` and `/proc/meminfo` directly, so it runs without a heavyweight runtime or background service, and keeps its resident memory around ~15 MB.

## Demo

![SysGauge demo](assets/sysgauge_demo.gif)

A short demo of the current look and behavior of SysGauge.

## Features

- **Lightweight**: small native binary (C / X11 / Cairo), low memory footprint (~15 MB RSS)
- **Analog + numeric**: black donut gauge with white arc fill and a numeric percentage readout
- **Load warning colors**: amber from 75%, red from 90%
- **Always on top**: override-redirect X11 window (oneko-style)
- **Resources integration**: double-click / `R` button / middle-click opens the Resources app
- **Toggle**: hide with the `×` button or `Esc`; bring it back via the app launcher (single-instance toggle)
- **Compact mode**: `−` button switches to a compact 64 px view with color-coded analog bars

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
- **Double-click / `R` button / middle-click**: open the Resources app
- **`Esc` / `×` button**: hide the gadget
- **`−` button**: toggle between normal and compact view (compact view shows color-coded analog bars for CPU and MEM)

Launch from your application menu or via the installed desktop entry. Relaunching while the gadget is already running toggles its visibility.

## License

This project is licensed under the **PolyForm Noncommercial License 1.0.0**.

You are only permitted to use this software for **personal, non-commercial** purposes. **Commercial use is prohibited.**

See the [LICENSE](LICENSE) file for the full license text.

## Japanese version

See [README.ja.md](README.ja.md) for the Japanese version of this document.
