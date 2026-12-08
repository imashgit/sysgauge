#!/usr/bin/python3
"""
SysGauge - lightweight SpaceX-style system monitor gadget for Ubuntu.

Shows CPU and memory usage as analog donut gauges with numeric readouts.
Designed to stay small and light so it can act as an early-warning indicator;
open the full Resources app from the menu when you need to act.
"""
import fcntl
import math
import os
import shutil
import signal
import subprocess
import sys

# Prefer X11 backend for reliable always-on-top gadget behavior (like oneko).
# On Wayland sessions this runs via XWayland, which supports keep-above reliably.
if os.environ.get("SYSGAUGE_BACKEND", "x11").lower() != "wayland":
    os.environ.setdefault("GDK_BACKEND", "x11")

import cairo
import gi
import psutil

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, GLib, Gtk  # noqa: E402

# Optional top-bar indicator (Ayatana AppIndicator).
APPINDICATOR = None
for _name in ("AyatanaAppIndicator3", "AppIndicator3"):
    try:
        gi.require_version(_name, "0.1")
        from gi.repository import AyatanaAppIndicator3 as _AI  # type: ignore

        APPINDICATOR = _AI
        break
    except Exception:
        continue

APP_NAME = "SysGauge"
APP_ID = "sysgauge"
UPDATE_MS = 1500
# Gauge geometry
GAUGE_RADIUS = 34
GAUGE_THICKNESS = 7
GAUGE_GAP_DEG = 70  # gap at bottom (degrees of open arc)
PADDING = 14
GAUGE_SPACING = 22
TITLE_H = 20
FOOTER_H = 14

# Colors (SpaceX-inspired: dark, high-contrast)
BG = (0.07, 0.07, 0.07)
TRACK = (0.18, 0.18, 0.18)
TEXT = (0.92, 0.92, 0.92)
MUTED = (0.55, 0.55, 0.55)
ACCENT = (0.95, 0.95, 0.95)
WARN = (0.95, 0.75, 0.20)   # amber
CRIT = (0.95, 0.30, 0.25)   # red
GOOD = (0.90, 0.90, 0.90)   # white


def clamp01(v):
    return max(0.0, min(1.0, v))


def color_for(value):
    """value is 0..100."""
    if value >= 90:
        return CRIT
    if value >= 75:
        return WARN
    return GOOD


def open_resources():
    """Launch the system resource viewer (light handoff, non-blocking)."""
    # Prefer the Ubuntu "Resources" app, then common fallbacks.
    candidates = [
        ["resources"],
        ["gnome-system-monitor"],
        ["missioncenter"],
        ["xfce4-taskmanager"],
        ["plasma-systemmonitor"],
    ]
    for cmd in candidates:
        if shutil.which(cmd[0]):
            try:
                subprocess.Popen(
                    cmd,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    start_new_session=True,
                )
                return True
            except Exception:
                continue
    return False


def _icon_path():
    here = os.path.dirname(os.path.abspath(__file__))
    local = os.path.join(here, "sysgauge.svg")
    if os.path.exists(local):
        return local
    return "sysgauge"


class Gauge:
    def __init__(self, label, get_value, get_subtext=None):
        self.label = label
        self.get_value = get_value  # returns 0..100
        self.get_subtext = get_subtext  # returns short string
        self.value = 0.0

    def refresh(self):
        try:
            v = float(self.get_value())
        except Exception:
            v = 0.0
        self.value = max(0.0, min(100.0, v))


class SysGaugeWindow(Gtk.Window):
    def __init__(self, on_visibility_changed=None, hide_on_close=False):
        super().__init__(title=APP_NAME)
        self._on_visibility_changed = on_visibility_changed
        self._hide_on_close = hide_on_close
        self.set_default_size(self._calc_width(), self._calc_height())
        self.set_resizable(False)
        self.set_keep_above(True)
        self.set_decorated(os.environ.get("SYSGAUGE_DECORATED") == "1")
        self.set_skip_taskbar_hint(False)
        self.set_type_hint(Gdk.WindowTypeHint.UTILITY)
        self.stick()  # show on all workspaces (handy for a gadget)

        # Icon for task switchers / window lists.
        icon = _icon_path()
        try:
            if os.path.isabs(icon):
                self.set_icon_from_file(icon)
            else:
                self.set_icon_name(icon)
        except Exception:
            pass

        # Allow transparency for rounded corners.
        screen = self.get_screen()
        visual = screen.get_rgba_visual()
        if visual:
            self.set_visual(visual)
        self.set_app_paintable(True)

        # Metrics
        # Prime cpu_percent so the first real reading is meaningful.
        psutil.cpu_percent(interval=None)
        self.gauges = [
            Gauge("CPU", lambda: psutil.cpu_percent(interval=None), self._cpu_subtext),
            Gauge("MEM", lambda: psutil.virtual_memory().percent, self._mem_subtext),
        ]

        self.area = Gtk.DrawingArea()
        self.area.set_size_request(self._calc_width(), self._calc_height())
        self.area.connect("draw", self.on_draw)
        self.add(self.area)

        # Mouse interaction
        self._press = None
        self.add_events(
            Gdk.EventMask.BUTTON_PRESS_MASK
            | Gdk.EventMask.BUTTON_RELEASE_MASK
            | Gdk.EventMask.POINTER_MOTION_MASK
        )
        self.connect("button-press-event", self.on_button_press)
        self.connect("button-release-event", self.on_button_release)
        self.connect("motion-notify-event", self.on_motion)

        # Keyboard shortcuts
        self.connect("key-press-event", self.on_key_press)

        # When an indicator is present, hide to OFF state instead of quitting.
        self.connect("delete-event", self._on_delete_event)

        # Initial position: top-right-ish so it stays out of the way.
        self._place_initial()

        # Refresh timer
        for g in self.gauges:
            g.refresh()
        GLib.timeout_add(UPDATE_MS, self._tick)

    def _calc_width(self):
        n = 2
        return PADDING * 2 + n * (GAUGE_RADIUS * 2) + (n - 1) * GAUGE_SPACING

    def _calc_height(self):
        # title + gauge + label inside + footer
        return TITLE_H + PADDING + GAUGE_RADIUS * 2 + 8 + FOOTER_H + 6

    def _place_initial(self):
        try:
            display = Gdk.Display.get_default()
            monitor = display.get_primary_monitor() or display.get_monitor(0)
            if monitor:
                geom = monitor.get_geometry()
                x = geom.x + geom.width - self._calc_width() - 24
                y = geom.y + 40
                self.move(max(geom.x, x), max(geom.y, y))
        except Exception:
            pass

    def _cpu_subtext(self):
        try:
            load1, _, _ = os.getloadavg()
            return f"load {load1:.2f}"
        except Exception:
            return ""

    def _mem_subtext(self):
        try:
            vm = psutil.virtual_memory()
            used_g = vm.used / (1024 ** 3)
            total_g = vm.total / (1024 ** 3)
            return f"{used_g:.1f}/{total_g:.1f}G"
        except Exception:
            return ""

    def _tick(self):
        for g in self.gauges:
            g.refresh()
        # Only redraw when visible to stay light.
        if self.get_visible():
            self.area.queue_draw()
        return True  # keep timer

    def _on_delete_event(self, _widget, _event):
        if self._hide_on_close:
            # Hide (OFF) instead of destroying the app; indicator keeps it alive.
            self.set_visible(False)
            if self._on_visibility_changed:
                self._on_visibility_changed(False)
            return True
        return False

    def set_gauge_visible(self, visible):
        self.set_visible(visible)
        if visible:
            # Re-assert keep-above so it stays in front of other windows.
            if self.get_keep_above():
                self.set_keep_above(True)
            self.present()
            self.area.queue_draw()
        if self._on_visibility_changed:
            self._on_visibility_changed(visible)

    # ---- input handling ----
    def on_button_press(self, _widget, event):
        if event.type == Gdk.EventType.DOUBLE_BUTTON_PRESS and event.button == 1:
            self._press = None
            open_resources()
            return True
        if event.button == 1:
            # Top-right "R" button opens Resources.
            w = self.get_allocated_width()
            if (event.x - (w - 14)) ** 2 + (event.y - 11) ** 2 <= 9 ** 2:
                open_resources()
                return True
            # Defer drag until motion so double-click still works.
            self._press = (event.button, event.x_root, event.y_root, event.time, event.x, event.y)
            return True
        if event.button == 3:
            self._show_menu(event)
            return True
        return False

    def on_button_release(self, _widget, _event):
        self._press = None
        return False

    def on_motion(self, _widget, event):
        if self._press is None:
            return False
        button, x_root, y_root, time, x0, y0 = self._press
        # Start window drag once the pointer moves a few pixels.
        if abs(event.x - x0) + abs(event.y - y0) < 4:
            return False
        self._press = None
        self.begin_move_drag(button, int(x_root), int(y_root), time)
        return True

    def on_key_press(self, _widget, event):
        key = Gdk.keyval_name(event.keyval)
        if key in ("Escape", "q", "Q"):
            if self._hide_on_close:
                # Hide (OFF) rather than quitting the whole app.
                self.set_gauge_visible(False)
            else:
                Gtk.main_quit()
            return True
        if key in ("r", "R"):
            open_resources()
            return True
        return False

    def _show_menu(self, event):
        menu = Gtk.Menu()

        item_open = Gtk.MenuItem(label="Open Resources")
        item_open.connect("activate", lambda *_: open_resources())
        menu.append(item_open)

        item_top = Gtk.CheckMenuItem(label="Always on top")
        item_top.set_active(self.get_keep_above())
        item_top.connect("toggled", lambda w: self.set_keep_above(w.get_active()))
        menu.append(item_top)

        if self._hide_on_close:
            item_hide = Gtk.MenuItem(label="Hide gauge (OFF)")
            item_hide.connect("activate", lambda *_: self.set_gauge_visible(False))
            menu.append(item_hide)

        menu.append(Gtk.SeparatorMenuItem())

        item_quit = Gtk.MenuItem(label="Quit SysGauge")
        item_quit.connect("activate", lambda *_: Gtk.main_quit())
        menu.append(item_quit)

        menu.show_all()
        menu.popup_at_pointer(event)

    # ---- drawing ----
    def on_draw(self, _area, cr):
        w = self.get_allocated_width()
        h = self.get_allocated_height()

        # Background with subtle rounded rect
        self._draw_background(cr, w, h)

        # Title
        cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
        cr.set_font_size(9)
        cr.set_source_rgb(*MUTED)
        title = "SYSTEM"
        ext = cr.text_extents(title)
        cr.move_to((w - ext.width) / 2 - ext.x_bearing, 14)
        cr.show_text(title)

        # Tiny hint dot (click target feel) / open-resources indicator
        self._draw_resources_hint(cr, w)

        # Gauges
        n = len(self.gauges)
        total_w = n * (GAUGE_RADIUS * 2) + (n - 1) * GAUGE_SPACING
        start_x = (w - total_w) / 2 + GAUGE_RADIUS
        cy = TITLE_H + PADDING + GAUGE_RADIUS

        for i, g in enumerate(self.gauges):
            cx = start_x + i * (GAUGE_RADIUS * 2 + GAUGE_SPACING)
            self._draw_gauge(cr, cx, cy, g)

        # Footer hint
        cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
        cr.set_font_size(7)
        cr.set_source_rgba(*MUTED, 0.8)
        hint = "R / dbl-click: Resources     Esc: " + ("hide" if self._hide_on_close else "quit")
        ext = cr.text_extents(hint)
        cr.move_to((w - ext.width) / 2 - ext.x_bearing, h - 6)
        cr.show_text(hint)

        return False

    def _draw_background(self, cr, w, h):
        radius = 10
        # Rounded rectangle
        cr.new_sub_path()
        cr.arc(w - radius, radius, radius, -math.pi / 2, 0)
        cr.arc(w - radius, h - radius, radius, 0, math.pi / 2)
        cr.arc(radius, h - radius, radius, math.pi / 2, math.pi)
        cr.arc(radius, radius, radius, math.pi, 3 * math.pi / 2)
        cr.close_path()
        cr.set_source_rgba(*BG, 0.96)
        cr.fill_preserve()
        # Border
        cr.set_source_rgba(0.35, 0.35, 0.35, 0.9)
        cr.set_line_width(1)
        cr.stroke()

    def _draw_resources_hint(self, cr, w):
        # Small "R" in a circle at top-right as an affordance to open Resources.
        cx, cy, r = w - 14, 11, 6
        cr.set_source_rgba(0.35, 0.35, 0.35, 0.9)
        cr.set_line_width(1)
        cr.arc(cx, cy, r, 0, 2 * math.pi)
        cr.stroke()
        cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
        cr.set_font_size(7)
        cr.set_source_rgb(*MUTED)
        t = "R"
        ext = cr.text_extents(t)
        cr.move_to(cx - ext.width / 2 - ext.x_bearing, cy - ext.height / 2 - ext.y_bearing)
        cr.show_text(t)

    def _draw_gauge(self, cr, cx, cy, gauge):
        value = clamp01(gauge.value / 100.0)
        color = color_for(gauge.value)

        # Angles: bottom gap, arc sweeps clockwise from start to end.
        gap = math.radians(GAUGE_GAP_DEG)
        start = math.pi / 2 + gap / 2  # bottom-left
        end = 2 * math.pi + math.pi / 2 - gap / 2  # bottom-right (full sweep minus gap)
        sweep = end - start

        # Track
        cr.set_line_width(GAUGE_THICKNESS)
        cr.set_line_cap(cairo.LINE_CAP_BUTT)
        cr.set_source_rgb(*TRACK)
        cr.arc(cx, cy, GAUGE_RADIUS - GAUGE_THICKNESS / 2, start, end)
        cr.stroke()

        # Value arc
        if value > 0.001:
            cr.set_source_rgb(*color)
            cr.set_line_width(GAUGE_THICKNESS)
            cr.set_line_cap(cairo.LINE_CAP_BUTT)
            cr.arc(cx, cy, GAUGE_RADIUS - GAUGE_THICKNESS / 2, start, start + sweep * value)
            cr.stroke()

        # Inner subtle ring for the "donut" look
        inner_r = GAUGE_RADIUS - GAUGE_THICKNESS - 2
        cr.set_source_rgba(0.25, 0.25, 0.25, 0.6)
        cr.set_line_width(0.8)
        cr.arc(cx, cy, inner_r, 0, 2 * math.pi)
        cr.stroke()

        # Percentage text (center)
        pct_text = f"{int(round(gauge.value))}"
        cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
        cr.set_font_size(16)
        cr.set_source_rgb(*TEXT)
        ext = cr.text_extents(pct_text)
        # small "%" suffix
        cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
        cr.set_font_size(8)
        pct_ext = cr.text_extents("%")

        total_w = ext.width + 1 + pct_ext.width
        base_x = cx - total_w / 2
        base_y = cy + ext.height / 2 - 2

        cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
        cr.set_font_size(16)
        cr.set_source_rgb(*TEXT)
        cr.move_to(base_x - ext.x_bearing, base_y)
        cr.show_text(pct_text)

        cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
        cr.set_font_size(8)
        cr.set_source_rgb(*MUTED)
        cr.move_to(base_x + ext.width + 1 - pct_ext.x_bearing, base_y)
        cr.show_text("%")

        # Label
        cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
        cr.set_font_size(8)
        cr.set_source_rgb(*MUTED)
        lab = gauge.label
        ext = cr.text_extents(lab)
        cr.move_to(cx - ext.width / 2 - ext.x_bearing, cy + 14)
        cr.show_text(lab)

        # Subtext (small, below gauge)
        sub = gauge.get_subtext() if gauge.get_subtext else ""
        if sub:
            cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
            cr.set_font_size(6.5)
            cr.set_source_rgba(*MUTED, 0.85)
            ext = cr.text_extents(sub)
            # place just below the donut
            sy = cy + GAUGE_RADIUS + 8
            cr.move_to(cx - ext.width / 2 - ext.x_bearing, sy)
            cr.show_text(sub)


class SysGaugeApp:
    """App controller: gauge window + optional top-bar indicator."""

    def __init__(self):
        self.indicator = None
        self._toggle_item = None
        self._updating_toggle = False
        has_indicator = APPINDICATOR is not None
        self.win = SysGaugeWindow(on_visibility_changed=self._sync_toggle, hide_on_close=has_indicator)

        if has_indicator:
            self._setup_indicator()

    def _setup_indicator(self):
        icon = _icon_path()
        # Use absolute icon path when available so it works without icon cache.
        icon_name = icon if os.path.isabs(icon) else APP_ID
        try:
            category = APPINDICATOR.IndicatorCategory.APPLICATION_STATUS
        except Exception:
            category = APPINDICATOR.IndicatorCategory.SYSTEM_SERVICES
        self.indicator = APPINDICATOR.Indicator.new(APP_ID, icon_name, category)
        self.indicator.set_status(APPINDICATOR.IndicatorStatus.ACTIVE)
        self.indicator.set_title(APP_NAME)

        menu = Gtk.Menu()

        toggle = Gtk.CheckMenuItem(label="Show Gauge")
        toggle.set_active(True)
        toggle.connect("toggled", self._on_toggle)
        menu.append(toggle)
        self._toggle_item = toggle

        menu.append(Gtk.SeparatorMenuItem())

        item_open = Gtk.MenuItem(label="Open Resources")
        item_open.connect("activate", lambda *_: open_resources())
        menu.append(item_open)

        menu.append(Gtk.SeparatorMenuItem())

        item_quit = Gtk.MenuItem(label="Quit SysGauge")
        item_quit.connect("activate", lambda *_: Gtk.main_quit())
        menu.append(item_quit)

        menu.show_all()
        self.indicator.set_menu(menu)

    def _on_toggle(self, item):
        if self._updating_toggle:
            return
        self.win.set_gauge_visible(item.get_active())

    def _sync_toggle(self, visible):
        if self._toggle_item is None:
            return
        self._updating_toggle = True
        try:
            self._toggle_item.set_active(visible)
        finally:
            self._updating_toggle = False

    def run(self):
        self.win.show_all()
        # Ensure always-on-top is active at startup.
        self.win.set_keep_above(True)
        self.win.present()


def _acquire_single_instance():
    """Return (lock_fp, is_primary). If not primary, ask existing instance to show."""
    runtime = os.environ.get("XDG_RUNTIME_DIR") or "/tmp"
    lock_path = os.path.join(runtime, "sysgauge.lock")
    fp = open(lock_path, "a+")
    try:
        fcntl.flock(fp.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        # Another instance is running: ask it to show itself.
        try:
            fp.seek(0)
            pid = int(fp.read().strip() or "0")
            if pid > 0:
                os.kill(pid, signal.SIGUSR1)
        except Exception:
            pass
        return fp, False
    # We are primary: record our PID.
    try:
        fp.seek(0)
        fp.truncate()
        fp.write(str(os.getpid()))
        fp.flush()
    except Exception:
        pass
    return fp, True


def main():
    # Handle Ctrl+C cleanly.
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    lock_fp, primary = _acquire_single_instance()
    if not primary:
        return

    app = SysGaugeApp()

    # When launched again, show the gauge (useful when hidden to top-bar indicator).
    def _handle_sigusr1(*_args):
        GLib.idle_add(app.win.set_gauge_visible, True)

    signal.signal(signal.SIGUSR1, _handle_sigusr1)

    app.run()
    Gtk.main()
    # Keep lock file handle alive until exit.
    try:
        lock_fp.close()
    except Exception:
        pass


if __name__ == "__main__":
    main()
