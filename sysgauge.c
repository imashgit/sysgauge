/*
 * SysGauge - lightweight analog donut CPU/Memory gauge gadget (C/X11/Cairo).
 *
 * Build:
 *   gcc -O2 -Wall -Wextra -o sysgauge sysgauge.c $(pkg-config --cflags --libs cairo x11) -lm
 */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define APP_NAME "SysGauge"
#define UPDATE_MS 1500
#define GAUGE_RADIUS 34.0
#define GAUGE_THICKNESS 7.0
#define GAUGE_GAP_DEG 70.0
#define PADDING 14.0
#define GAUGE_SPACING 22.0
#define TITLE_H 20.0
#define FOOTER_H 14.0
#define COMPACT_H 64

typedef struct {
    const char *label;
    double value; /* 0..100 */
    char sub[64];
} Gauge;

static volatile sig_atomic_t g_show = 0;
static volatile sig_atomic_t g_running = 1;

static int ignore_x_error(Display *dpy, XErrorEvent *ev) {
    (void)dpy; (void)ev;
    /* BadMatch/BadWindow can legitimately occur when the window is
     * unmapped (hidden) and we still touch it; never let Xlib exit. */
    return 0;
}
static Display *g_dpy = NULL;
static Window g_win = 0;
static Atom g_atom_net_state = 0;
static Atom g_atom_net_state_above = 0;
static Atom g_atom_net_state_sticky = 0;
static Atom g_atom_net_state_skip_taskbar = 0;
static Atom g_atom_net_state_skip_pager = 0;
static Atom g_atom_net_wm_window_type = 0;
static Atom g_atom_net_wm_window_type_utility = 0;
static Atom g_atom_wm_protocols = 0;
static Atom g_atom_wm_delete = 0;
static Atom g_atom_motif_hints = 0;

static bool g_gpu_enabled = true;
static int g_n_gauges = 3;
static Window g_set_win = 0;
static bool g_set_mapped = false;
static int g_set_x = 0, g_set_y = 0;

static double clamp01(double v) {
    if (v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

static void color_for(double value, double *r, double *g, double *b) {
    if (value >= 90.0) { *r = 0.95; *g = 0.30; *b = 0.25; return; }
    if (value >= 75.0) { *r = 0.95; *g = 0.75; *b = 0.20; return; }
    *r = 0.90; *g = 0.90; *b = 0.90;
}

static void run_cmd(const char *cmd) {
    pid_t pid = fork();
    if (pid == 0) {
        /* Restore default SIGCHLD semantics for the spawned app.
         * (The parent ignores SIGCHLD to auto-reap; inheriting that makes
         * apps that use waitpid(), e.g. Resources, fail with ECHILD.) */
        signal(SIGCHLD, SIG_DFL);
        setsid();
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) {
            dup2(fd, STDIN_FILENO);
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > 2) close(fd);
        }
        execlp(cmd, cmd, (char *)NULL);
        int e = errno;
        int efd = open("/tmp/sysgauge-exec.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (efd >= 0) {
            char msg[256];
            int n = snprintf(msg, sizeof(msg), "exec %s failed: %s\n", cmd, strerror(e));
            if (n > 0) { ssize_t wr = write(efd, msg, (size_t)n); (void)wr; }
            close(efd);
        }
        _exit(127);
    }
    /* parent returns immediately; SIGCHLD is ignored */
}

static bool command_exists(const char *cmd) {
    const char *path = getenv("PATH");
    if (!path) path = "/usr/bin:/bin";
    char buf[1024];
    const char *p = path;
    while (*p) {
        const char *q = strchr(p, ':');
        size_t len = q ? (size_t)(q - p) : strlen(p);
        if (len > 0 && len + 1 + strlen(cmd) + 1 < sizeof(buf)) {
            memcpy(buf, p, len);
            buf[len] = '/';
            strcpy(buf + len + 1, cmd);
            if (access(buf, X_OK) == 0) return true;
        }
        if (!q) break;
        p = q + 1;
    }
    return false;
}

static void open_resources(void) {
    /* Prefer the exact path to avoid PATH surprises in desktop sessions. */
    if (access("/usr/bin/resources", X_OK) == 0) {
        run_cmd("/usr/bin/resources");
        return;
    }
    const char *cmds[] = {
        "resources",
        "gnome-system-monitor",
        "missioncenter",
        "xfce4-taskmanager",
        "plasma-systemmonitor",
        NULL
    };
    for (int i = 0; cmds[i]; i++) {
        if (command_exists(cmds[i])) {
            run_cmd(cmds[i]);
            return;
        }
    }
    /* last resort */
    run_cmd("xdg-open");
}

static int read_cpu(double *out_percent) {
    static unsigned long long prev_idle = 0, prev_total = 0;
    static int have_prev = 0;
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return -1;
    char buf[256];
    if (!fgets(buf, sizeof(buf), f)) { fclose(f); return -1; }
    fclose(f);
    unsigned long long user=0,nicev=0,systemv=0,idle=0,iowait=0,irq=0,softirq=0,steal=0,guest=0,guest_nice=0;
    int n = sscanf(buf, "cpu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &user,&nicev,&systemv,&idle,&iowait,&irq,&softirq,&steal,&guest,&guest_nice);
    if (n < 4) return -1;
    unsigned long long idle_all = idle + iowait;
    unsigned long long non_idle = user + nicev + systemv + irq + softirq + steal;
    unsigned long long total = idle_all + non_idle;
    if (!have_prev) {
        prev_idle = idle_all; prev_total = total; have_prev = 1;
        *out_percent = 0.0;
        return 0;
    }
    unsigned long long totald = total - prev_total;
    unsigned long long idled = idle_all - prev_idle;
    prev_idle = idle_all; prev_total = total;
    if (totald == 0) { *out_percent = 0.0; return 0; }
    double busy = (double)(totald - idled) * 100.0 / (double)totald;
    if (busy < 0) busy = 0;
    if (busy > 100) busy = 100;
    *out_percent = busy;
    return 0;
}

static int read_mem(double *out_percent, char *sub, size_t subsz) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return -1;
    char key[64];
    unsigned long long val = 0;
    char unit[32];
    unsigned long long mem_total = 0, mem_avail = 0;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%63[^:]: %llu %31s", key, &val, unit) >= 2) {
            if (strcmp(key, "MemTotal") == 0) mem_total = val;
            else if (strcmp(key, "MemAvailable") == 0) mem_avail = val;
        }
        if (mem_total && mem_avail) break;
    }
    fclose(f);
    if (!mem_total) return -1;
    unsigned long long used = mem_total - mem_avail;
    *out_percent = (double)used * 100.0 / (double)mem_total;
    double used_g = (double)used / (1024.0 * 1024.0);
    double total_g = (double)mem_total / (1024.0 * 1024.0);
    snprintf(sub, subsz, "%.1f/%.1fG", used_g, total_g);
    return 0;
}

static void read_load(char *out, size_t outsz) {
    double l1 = 0;
    FILE *f = fopen("/proc/loadavg", "r");
    if (f) {
        if (fscanf(f, "%lf", &l1) == 1) {
            snprintf(out, outsz, "load %.2f", l1);
        } else {
            out[0] = '\0';
        }
        fclose(f);
    } else {
        out[0] = '\0';
    }
}

static int read_gpu(double *out_percent) {
    /* Best-effort discrete GPU utilization via nvidia-smi. */
    const char *cmd = "nvidia-smi -q -i 0 --query-gpu=utilization.gpu --format=csv,noheader,nounits 2>/dev/null";
    FILE *f = popen(cmd, "r");
    if (!f) return -1;
    char buf[256];
    double v = -1.0;
    if (fgets(buf, sizeof(buf), f)) { sscanf(buf, "%lf", &v); }
    pclose(f);
    if (v >= 0.0) { *out_percent = v; return 0; }
    return -1;
}

static void update_gauges(Gauge *gauges) {
    double cpu = 0.0;
    if (read_cpu(&cpu) == 0) gauges[0].value = cpu;
    read_load(gauges[0].sub, sizeof(gauges[0].sub));

    double mem = 0.0;
    gauges[1].sub[0] = '\0';
    if (read_mem(&mem, gauges[1].sub, sizeof(gauges[1].sub)) == 0) gauges[1].value = mem;

    if (g_n_gauges >= 3) {
        double gpu = 0.0;
        if (read_gpu(&gpu) == 0) {
            gauges[2].label = "GPU";
            gauges[2].value = gpu;
            gauges[2].sub[0] = '\0';
        }
    }
}

static void draw_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void draw_text_center(cairo_t *cr, double cx, double y, const char *text,
                             const char *family, cairo_font_slant_t slant, cairo_font_weight_t weight,
                             double size, double r, double g, double b, double a) {
    cairo_select_font_face(cr, family, slant, weight);
    cairo_set_font_size(cr, size);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, text, &ext);
    cairo_move_to(cr, cx - ext.width / 2.0 - ext.x_bearing, y);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_show_text(cr, text);
    cairo_new_path(cr);
}

static void draw_gauge(cairo_t *cr, double cx, double cy, Gauge *g) {
    double value = clamp01(g->value / 100.0);
    double vr, vg, vb; color_for(g->value, &vr, &vg, &vb);

    double gap = GAUGE_GAP_DEG * M_PI / 180.0;
    double start = M_PI / 2.0 + gap / 2.0;
    double end = 2.0 * M_PI + M_PI / 2.0 - gap / 2.0;
    double sweep = end - start;
    double radius = GAUGE_RADIUS - GAUGE_THICKNESS / 2.0;

    /* Track */
    cairo_new_path(cr);
    cairo_set_line_width(cr, GAUGE_THICKNESS);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_source_rgb(cr, 0.18, 0.18, 0.18);
    cairo_arc(cr, cx, cy, radius, start, end);
    cairo_stroke(cr);

    /* Value arc */
    if (value > 0.001) {
        cairo_new_path(cr);
        cairo_set_source_rgb(cr, vr, vg, vb);
        cairo_set_line_width(cr, GAUGE_THICKNESS);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        cairo_arc(cr, cx, cy, radius, start, start + sweep * value);
        cairo_stroke(cr);
    }

    /* (inner ring removed for cleaner look) */

    /* Percent text */
    char pct[16];
    snprintf(pct, sizeof(pct), "%d", (int)(g->value + 0.5));
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 16.0);
    cairo_text_extents_t ext_num;
    cairo_text_extents(cr, pct, &ext_num);

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 8.0);
    cairo_text_extents_t ext_pct;
    cairo_text_extents(cr, "%", &ext_pct);

    double total_w = ext_num.width + 1.0 + ext_pct.width;
    double base_x = cx - total_w / 2.0;
    double base_y = cy + ext_num.height / 2.0 - 2.0;

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 16.0);
    cairo_set_source_rgb(cr, 0.92, 0.92, 0.92);
    cairo_move_to(cr, base_x - ext_num.x_bearing, base_y);
    cairo_show_text(cr, pct);

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 8.0);
    cairo_set_source_rgb(cr, 0.55, 0.55, 0.55);
    cairo_move_to(cr, base_x + ext_num.width + 1.0 - ext_pct.x_bearing, base_y);
    cairo_show_text(cr, "%");

    /* Label */
    draw_text_center(cr, cx, cy + 14.0, g->label, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 8.0, 0.55, 0.55, 0.55, 1.0);

    /* Subtext */
    if (g->sub[0]) {
        draw_text_center(cr, cx, cy + GAUGE_RADIUS + 8.0, g->sub, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL, 7.5, 0.70, 0.70, 0.70, 1.0);
    }
}

static void draw_bar(cairo_t *cr, double x, double y, double w, double h, double value) {
    double v = clamp01(value / 100.0);
    double r, g, b;
    color_for(value, &r, &g, &b);

    /* Track */
    draw_rounded_rect(cr, x, y, w, h, h / 2.0);
    cairo_set_source_rgb(cr, 0.20, 0.20, 0.20);
    cairo_fill(cr);

    /* Fill */
    if (v > 0.004) {
        double fw = w * v;
        if (fw < h) fw = h;
        draw_rounded_rect(cr, x, y, fw, h, h / 2.0);
        cairo_set_source_rgb(cr, r, g, b);
        cairo_fill(cr);
    }

    /* Tick notches at 25 / 50 / 75 % */
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgba(cr, 0.07, 0.07, 0.07, 0.9);
    for (int i = 1; i <= 3; i++) {
        double tx = x + w * (double)i / 4.0;
        cairo_new_path(cr);
        cairo_move_to(cr, tx, y - 1.0);
        cairo_line_to(cr, tx, y + h + 1.0);
        cairo_stroke(cr);
    }
}

static void draw_compact_row(cairo_t *cr, int width, double cy, const char *label, double value) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%s %d%%", label, (int)(value + 0.5));

    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 8.5);
    cairo_set_source_rgb(cr, 0.80, 0.80, 0.80);
    cairo_move_to(cr, 12.0, cy);
    cairo_show_text(cr, buf);
    cairo_new_path(cr);

    double bar_x = 64.0;
    double bar_w = width - bar_x - 12.0;
    draw_bar(cr, bar_x, cy - 7.0, bar_w, 7.0, value);
}

static void draw_compact(Gauge *gauges, int width, int height, cairo_t *cr) {
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);

    draw_rounded_rect(cr, 0, 0, width, height, 8);
    cairo_set_source_rgba(cr, 0.07, 0.07, 0.07, 0.96);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    /* Title */
    draw_text_center(cr, width / 2.0, 13.0, "SYSTEM", "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 9.0, 0.78, 0.78, 0.78, 1.0);

    /* R button */
    double rcx = width - 14.0, rcy = 10.0, rr = 6.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, rcx, rcy, rr, 0, 2 * M_PI);
    cairo_stroke(cr);
    draw_text_center(cr, rcx, rcy + 3.0, "R", "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 7.0, 0.55, 0.55, 0.55, 1.0);

    /* Expand button */
    double mcx = width - 32.0, mcy = 10.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, mcx, mcy, rr, 0, 2 * M_PI);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.70, 0.70, 0.70, 1.0);
    cairo_set_line_width(cr, 1.2);
    cairo_move_to(cr, mcx - 3.0, mcy + 3.0);
    cairo_line_to(cr, mcx + 3.0, mcy + 3.0);
    cairo_move_to(cr, mcx, mcy + 3.0);
    cairo_line_to(cr, mcx, mcy - 1.0);
    cairo_stroke(cr);

    /* Hide button */
    double hcx = width - 51.0, hcy = 10.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, hcx, hcy, rr, 0, 2 * M_PI);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.70, 0.70, 0.70, 1.0);
    cairo_set_line_width(cr, 1.2);
    cairo_move_to(cr, hcx - 2.6, hcy - 2.6);
    cairo_line_to(cr, hcx + 2.6, hcy + 2.6);
    cairo_move_to(cr, hcx + 2.6, hcy - 2.6);
    cairo_line_to(cr, hcx - 2.6, hcy + 2.6);
    cairo_stroke(cr);

    /* Analog bars */
    for (int i = 0; i < g_n_gauges; i++) {
        draw_compact_row(cr, width, 34.0 + i * 18.0, gauges[i].label, gauges[i].value);
    }
}

static void draw_settings(cairo_t *cr, int w, int h, Gauge *gauges) {
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);

    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.07, 0.07, 0.07, 0.96);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    draw_text_center(cr, w / 2.0, 14.0, "SYSGAUGE", "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 10.0, 0.78, 0.78, 0.78, 1.0);

    int y = 36;
    for (int i = 0; i < g_n_gauges; i++) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%s %d%%", gauges[i].label, (int)(gauges[i].value + 0.5));
        draw_text_center(cr, w / 2.0, y, buf, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL, 9.0, 0.70, 0.70, 0.70, 1.0);
        y += 16;
    }

    /* Up button */
    double upx = 40.0, upy = 104.0, upr = 8.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, upx, upy, upr, 0, 2 * M_PI);
    cairo_stroke(cr);
    draw_text_center(cr, upx, upy + 3.0, "U", "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 7.0, 0.55, 0.55, 0.55, 1.0);

    /* Down button */
    double dnx = 80.0, dny = 104.0, dnr = 8.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, dnx, dny, dnr, 0, 2 * M_PI);
    cairo_stroke(cr);
    draw_text_center(cr, dnx, dny + 3.0, "D", "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 7.0, 0.55, 0.55, 0.55, 1.0);

    /* Close button */
    double clx = 150.0, cly = 104.0, clr = 8.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, clx, cly, clr, 0, 2 * M_PI);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.70, 0.70, 0.70, 1.0);
    cairo_set_line_width(cr, 1.2);
    cairo_move_to(cr, clx - 2.6, cly - 2.6);
    cairo_line_to(cr, clx + 2.6, cly + 2.6);
    cairo_move_to(cr, clx + 2.6, cly - 2.6);
    cairo_line_to(cr, clx - 2.6, cly + 2.6);
    cairo_stroke(cr);

    /* GPU toggle row */
    draw_text_center(cr, w / 2.0, 88.0, g_gpu_enabled ? "GPU: ON" : "GPU: OFF", "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 9.0, 0.80, 0.80, 0.80, 1.0);
}

static void draw(Gauge *gauges, int width, int height, cairo_t *cr, bool compact) {
    if (compact) {
        draw_compact(gauges, width, height, cr);
        return;
    }
    /* Clear transparent */
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);

    /* Background */
    draw_rounded_rect(cr, 0, 0, width, height, 10);
    cairo_set_source_rgba(cr, 0.07, 0.07, 0.07, 0.96);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    /* Title */
    draw_text_center(cr, width / 2.0, 14.0, "SYSTEM", "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 10.0, 0.78, 0.78, 0.78, 1.0);

    /* R button */
    double rcx = width - 14.0, rcy = 11.0, rr = 6.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, rcx, rcy, rr, 0, 2 * M_PI);
    cairo_stroke(cr);
    draw_text_center(cr, rcx, rcy + 3.0, "R", "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD, 7.0, 0.60, 0.60, 0.60, 1.0);

    /* Compact (minimize) button */
    double mcx = width - 32.0, mcy = 11.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, mcx, mcy, rr, 0, 2 * M_PI);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.70, 0.70, 0.70, 1.0);
    cairo_set_line_width(cr, 1.2);
    cairo_move_to(cr, mcx - 3.0, mcy + 3.0);
    cairo_line_to(cr, mcx + 3.0, mcy + 3.0);
    cairo_stroke(cr);

    /* Hide button */
    double hcx = width - 51.0, hcy = 11.0;
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.35, 0.35, 0.35, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_arc(cr, hcx, hcy, rr, 0, 2 * M_PI);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 0.70, 0.70, 0.70, 1.0);
    cairo_set_line_width(cr, 1.2);
    cairo_move_to(cr, hcx - 2.6, hcy - 2.6);
    cairo_line_to(cr, hcx + 2.6, hcy + 2.6);
    cairo_move_to(cr, hcx + 2.6, hcy - 2.6);
    cairo_line_to(cr, hcx - 2.6, hcy + 2.6);
    cairo_stroke(cr);

    /* Gauges */
    int n = g_n_gauges;
    double total_w = n * (GAUGE_RADIUS * 2.0) + (n - 1) * GAUGE_SPACING;
    double start_x = (width - total_w) / 2.0 + GAUGE_RADIUS;
    double cy = TITLE_H + PADDING + GAUGE_RADIUS;
    for (int i = 0; i < n; i++) {
        double cx = start_x + i * (GAUGE_RADIUS * 2.0 + GAUGE_SPACING);
        draw_gauge(cr, cx, cy, &gauges[i]);
    }

    /* Footer */
    draw_text_center(cr, width / 2.0, height - 6.0, "R: Resources   -: compact   x: hide", "Sans",
                     CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL, 6.5, 0.58, 0.58, 0.58, 0.85);
}

static void send_net_wm_state(Display *dpy, Window win, Atom prop, Atom a1) {
    XEvent e;
    memset(&e, 0, sizeof(e));
    e.xclient.type = ClientMessage;
    e.xclient.serial = 0;
    e.xclient.send_event = True;
    e.xclient.display = dpy;
    e.xclient.window = win;
    e.xclient.message_type = prop;
    e.xclient.format = 32;
    e.xclient.data.l[0] = 1; /* _NET_WM_STATE_ADD */
    e.xclient.data.l[1] = (long)a1;
    e.xclient.data.l[2] = 0;
    e.xclient.data.l[3] = 1; /* normal application */
    e.xclient.data.l[4] = 0;
    XSendEvent(dpy, DefaultRootWindow(dpy), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
}

static void set_window_props(Display *dpy, Window win) {
    g_atom_net_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    g_atom_net_state_above = XInternAtom(dpy, "_NET_WM_STATE_ABOVE", False);
    g_atom_net_state_sticky = XInternAtom(dpy, "_NET_WM_STATE_STICKY", False);
    g_atom_net_state_skip_taskbar = XInternAtom(dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
    g_atom_net_state_skip_pager = XInternAtom(dpy, "_NET_WM_STATE_SKIP_PAGER", False);
    g_atom_net_wm_window_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    g_atom_net_wm_window_type_utility = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_UTILITY", False);
    g_atom_wm_protocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
    g_atom_wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    g_atom_motif_hints = XInternAtom(dpy, "_MOTIF_WM_HINTS", False);

    XChangeProperty(dpy, win, g_atom_net_wm_window_type, XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)&g_atom_net_wm_window_type_utility, 1);

    Atom states[4] = { g_atom_net_state_above, g_atom_net_state_sticky, g_atom_net_state_skip_taskbar, g_atom_net_state_skip_pager };
    XChangeProperty(dpy, win, g_atom_net_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)states, 4);

    XSetWMProtocols(dpy, win, &g_atom_wm_delete, 1);

    /* Motif hints: remove decorations */
    struct { unsigned long flags; unsigned long functions; unsigned long decorations; long input_mode; unsigned long status; } hints;
    memset(&hints, 0, sizeof(hints));
    hints.flags = 2; /* MWM_HINTS_DECORATIONS */
    hints.decorations = 0;
    XChangeProperty(dpy, win, g_atom_motif_hints, g_atom_motif_hints, 32, PropModeReplace,
                    (unsigned char *)&hints, 5);

    /* Also request ABOVE via client message (helps some WMs) */
    send_net_wm_state(dpy, win, g_atom_net_state, g_atom_net_state_above);
    send_net_wm_state(dpy, win, g_atom_net_state, g_atom_net_state_sticky);
}

static void set_fixed_size(Display *dpy, Window win, int w, int h) {
    XSizeHints sh;
    memset(&sh, 0, sizeof(sh));
    sh.flags = PMinSize | PMaxSize;
    sh.min_width = sh.max_width = w;
    sh.min_height = sh.max_height = h;
    XSetWMNormalHints(dpy, win, &sh);
}

static void set_class_hint(Display *dpy, Window win) {
    XClassHint *ch = XAllocClassHint();
    if (ch) {
        ch->res_name = (char *)"sysgauge";
        ch->res_class = (char *)"SysGauge";
        XSetClassHint(dpy, win, ch);
        XFree(ch);
    }
    XStoreName(dpy, win, APP_NAME);
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void handle_sigusr1(int sig) { (void)sig; g_show = 1; }
static void handle_term(int sig) { (void)sig; g_running = 0; }

static int acquire_lock(void) {
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    char path[512];
    if (runtime && runtime[0]) snprintf(path, sizeof(path), "%s/sysgauge.lock", runtime);
    else snprintf(path, sizeof(path), "/tmp/sysgauge.lock");
    int fd = open(path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        /* already running */
        char buf[64]; ssize_t n = read(fd, buf, sizeof(buf)-1);
        if (n > 0) {
            buf[n] = '\0';
            pid_t pid = (pid_t)atoi(buf);
            if (pid > 0) kill(pid, SIGUSR1);
        }
        close(fd);
        return -2; /* not primary */
    }
    /* primary */
    if (ftruncate(fd, 0) != 0) { /* ignore */ }
    char buf[64]; int len = snprintf(buf, sizeof(buf), "%d", (int)getpid());
    if (len > 0) {
        ssize_t w = write(fd, buf, (size_t)len);
        (void)w;
    }
    return fd;
}

static bool point_in_r_button(int x, int y, int width) {
    double rcx = width - 14.0, rcy = 11.0;
    double dx = x - rcx, dy = y - rcy;
    return (dx*dx + dy*dy) <= 12.0*12.0;
}

static bool point_in_compact_button(int x, int y, int width) {
    double rcx = width - 32.0, rcy = 11.0;
    double dx = x - rcx, dy = y - rcy;
    return (dx*dx + dy*dy) <= 12.0*12.0;
}

static bool point_in_hide_button(int x, int y, int width) {
    double rcx = width - 51.0, rcy = 11.0;
    double dx = x - rcx, dy = y - rcy;
    return (dx*dx + dy*dy) <= 12.0*12.0;
}

static void apply_compact(Display *dpy, Window win, cairo_surface_t *surface, cairo_t *cr,
                          Gauge *gauges, int width, int full_h, int *height,
                          bool *compact, bool new_state, bool visible) {
    *compact = new_state;
    *height = new_state ? ((g_n_gauges > 2) ? 82 : COMPACT_H) : full_h;
    set_fixed_size(dpy, win, width, *height);
    XResizeWindow(dpy, win, (unsigned)width, (unsigned)*height);
    cairo_xlib_surface_set_size(surface, width, *height);
    if (visible) {
        draw(gauges, width, *height, cr, *compact);
        cairo_surface_flush(surface);
        XFlush(dpy);
    }
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    signal(SIGCHLD, SIG_IGN);

    int lockfd = acquire_lock();
    if (lockfd == -2) return 0; /* toggled existing */
    if (lockfd < 0) {
        fprintf(stderr, "sysgauge: failed to create lock\n");
        /* continue anyway */
    }

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "sysgauge: cannot open X display (set DISPLAY or run under XWayland)\n");
        return 1;
    }
    XSetErrorHandler(ignore_x_error);
    g_dpy = dpy;
    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);

    int width = (int)(PADDING * 2 + g_n_gauges * (GAUGE_RADIUS * 2.0) + (g_n_gauges - 1) * GAUGE_SPACING);
    int height = (int)(TITLE_H + PADDING + GAUGE_RADIUS * 2 + 8 + FOOTER_H + 6);

    /* Position top-right */
    int sw = DisplayWidth(dpy, screen);
    int sx = sw - width - 24;
    int sy = 40;
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;

    XVisualInfo vinfo;
    Visual *visual = DefaultVisual(dpy, screen);
    int depth = DefaultDepth(dpy, screen);
    Colormap colormap = DefaultColormap(dpy, screen);
    bool have_argb = XMatchVisualInfo(dpy, screen, 32, TrueColor, &vinfo);
    if (have_argb) {
        visual = vinfo.visual;
        depth = vinfo.depth;
        colormap = XCreateColormap(dpy, root, visual, AllocNone);
    }

    XSetWindowAttributes attrs;
    memset(&attrs, 0, sizeof(attrs));
    attrs.colormap = colormap;
    attrs.background_pixel = BlackPixel(dpy, screen);
    attrs.border_pixel = BlackPixel(dpy, screen);
    attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask | StructureNotifyMask;
    /* Override-redirect: compositor keeps it above normal windows (like oneko). */
    attrs.override_redirect = True;

    Window win = XCreateWindow(dpy, root, sx, sy, (unsigned)width, (unsigned)height, 0,
                               depth, InputOutput, visual,
                               CWColormap | CWBackPixel | CWBorderPixel | CWEventMask | CWOverrideRedirect, &attrs);
    g_win = win;

    set_window_props(dpy, win);
    set_class_hint(dpy, win);

    /* Set WM_NORMAL_HINTS to fixed size */
    set_fixed_size(dpy, win, width, height);

    cairo_surface_t *set_surface = NULL;
    cairo_t *set_cr = NULL;

    /* Settings popup window (override-redirect, small) */
    {
        XWindowAttributes sw;
        XGetWindowAttributes(dpy, win, &sw);
        g_set_x = sw.x + sw.width + 8;
        g_set_y = sw.y + sw.height + 8;
        XWindowAttributes sa;
        XGetWindowAttributes(dpy, win, &sa);
        XSetWindowAttributes sattrs;
        memset(&sattrs, 0, sizeof(sattrs));
        sattrs.colormap = sa.colormap;
        sattrs.background_pixel = BlackPixel(dpy, screen);
        sattrs.border_pixel = BlackPixel(dpy, screen);
        sattrs.override_redirect = True;
        sattrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask;
        Window set_win = XCreateWindow(dpy, root, g_set_x, g_set_y, 180, 120, 0, depth, InputOutput, visual,
                                     CWColormap | CWBackPixel | CWBorderPixel | CWEventMask | CWOverrideRedirect, &sattrs);
        g_set_win = set_win;
        set_window_props(dpy, set_win);
        XMapRaised(dpy, set_win);
        g_set_mapped = true;
        set_surface = cairo_xlib_surface_create(dpy, g_set_win, visual, 180, 120);
        set_cr = cairo_create(set_surface);
    }

    cairo_surface_t *surface = cairo_xlib_surface_create(dpy, win, visual, width, height);
    cairo_t *cr = cairo_create(surface);

    Gauge gauges[3];
    memset(gauges, 0, sizeof(gauges));
    gauges[0].label = "CPU"; gauges[0].value = 0; gauges[0].sub[0] = '\0';
    gauges[1].label = "MEM"; gauges[1].value = 0; gauges[1].sub[0] = '\0';

    /* Prime CPU */
    update_gauges(gauges);
    gauges[0].value = 0;

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigusr1;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = handle_term;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    XMapRaised(dpy, win);
    XFlush(dpy);

    /* Re-assert above after map */
    send_net_wm_state(dpy, win, g_atom_net_state, g_atom_net_state_above);

    bool visible = true;
    bool dragging = false;
    int drag_start_root_x = 0, drag_start_root_y = 0;
    int drag_win_x = 0, drag_win_y = 0;
    int press_x = 0, press_y = 0;
    bool press_pending = false;
    long long last_click_time = -1; /* monotonic ms; avoids bad X timestamps */
    int last_click_x = 0, last_click_y = 0;

    long long next_update = now_ms();

    bool compact = false;
    int full_h = height;

    /* Draw initial */
    update_gauges(gauges);
    draw(gauges, width, height, cr, compact);
    cairo_surface_flush(surface);
    XFlush(dpy);
    next_update = now_ms() + UPDATE_MS;

    int xfd = ConnectionNumber(dpy);
    while (g_running) {
        /* Handle SIGUSR1 toggle */
        if (g_show) {
            g_show = 0;
            if (visible) {
                /* toggle off */
                XUnmapWindow(dpy, win);
                visible = false;
            } else {
                XMapRaised(dpy, win);
                XRaiseWindow(dpy, win);
                send_net_wm_state(dpy, win, g_atom_net_state, g_atom_net_state_above);
                visible = true;
                update_gauges(gauges);
                draw(gauges, width, height, cr, compact);
                cairo_surface_flush(surface);
            }
            XFlush(dpy);
        }

        /* Drain events */
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            switch (ev.type) {
            case Expose:
                if (visible && ev.xexpose.window == win) {
                    if (ev.xexpose.count == 0) {
                        draw(gauges, width, height, cr, compact);
                        cairo_surface_flush(surface);
                        XFlush(dpy);
                    }
                } else if (g_set_mapped && ev.xexpose.window == g_set_win) {
                    if (ev.xexpose.count == 0) {
                        draw_settings(set_cr, 180, 120, gauges);
                        cairo_surface_flush(set_surface);
                        XFlush(dpy);
                    }
                }
                break;
            case ClientMessage:
                if ((Atom)ev.xclient.message_type == g_atom_wm_protocols &&
                    (Atom)ev.xclient.data.l[0] == g_atom_wm_delete) {
                    /* hide instead of quit (toggle by launching icon again) */
                    XUnmapWindow(dpy, win);
                    visible = false;
                    XFlush(dpy);
                }
                break;
            case ButtonPress:
                if (ev.xbutton.window == g_set_win) {
                    if (ev.xbutton.button == Button1) {
                        double dx = ev.xbutton.x - 40.0;
                        double dy = ev.xbutton.y - 104.0;
                        if (dx * dx + dy * dy <= 9.0 * 9.0) {
                            if (g_n_gauges >= 3) {
                                Gauge tmp = gauges[g_n_gauges - 1];
                                gauges[g_n_gauges - 1] = gauges[g_n_gauges - 2];
                                gauges[g_n_gauges - 2] = tmp;
                                draw(gauges, width, height, cr, compact);
                                cairo_surface_flush(surface);
                                XFlush(dpy);
                            }
                        }
                        dx = ev.xbutton.x - 80.0;
                        dy = ev.xbutton.y - 104.0;
                        if (dx * dx + dy * dy <= 9.0 * 9.0) {
                            if (g_n_gauges >= 3) {
                                Gauge tmp = gauges[g_n_gauges - 1];
                                gauges[g_n_gauges - 1] = gauges[g_n_gauges - 2];
                                gauges[g_n_gauges - 2] = tmp;
                            }
                            draw(gauges, width, height, cr, compact);
                            cairo_surface_flush(surface);
                            XFlush(dpy);
                        }
                        {
                            double cdx = ev.xbutton.x - 150.0;
                            double cdy = ev.xbutton.y - 104.0;
                            if (cdx * cdx + cdy * cdy <= 9.0 * 9.0) {
                                XUnmapWindow(dpy, g_set_win);
                                g_set_mapped = false;
                                draw(gauges, width, height, cr, compact);
                                cairo_surface_flush(surface);
                                XFlush(dpy);
                            }
                        }
                        if (ev.xbutton.x >= 10.0 && ev.xbutton.x <= 170.0 && ev.xbutton.y >= 80.0 && ev.xbutton.y <= 96.0) {
                            g_gpu_enabled = !g_gpu_enabled;
                            g_n_gauges = g_gpu_enabled ? 3 : 2;
                            int new_w = (int)(PADDING * 2 + g_n_gauges * (GAUGE_RADIUS * 2.0) + (g_n_gauges - 1) * GAUGE_SPACING);
                            XResizeWindow(dpy, win, (unsigned)new_w, (unsigned)height);
                            cairo_xlib_surface_set_size(surface, new_w, height);
                            draw(gauges, width, height, cr, compact);
                            cairo_surface_flush(surface);
                            XFlush(dpy);
                        }
                    }
                    break;
                }
                if (ev.xbutton.button == Button1) {
                    /* detect double click (time only + generous position tolerance) */
                    long long click_now = now_ms();
                    bool is_double = false;
                    if (last_click_time >= 0 && (click_now - last_click_time) < 900 &&
                        abs(ev.xbutton.x - last_click_x) < 22 &&
                        abs(ev.xbutton.y - last_click_y) < 22) {
                        is_double = true;
                    }
                    last_click_time = click_now;
                    last_click_x = ev.xbutton.x;
                    last_click_y = ev.xbutton.y;

                    if (point_in_hide_button(ev.xbutton.x, ev.xbutton.y, width)) {
                        press_pending = false;
                        dragging = false;
                        XUnmapWindow(dpy, win);
                        visible = false;
                        XFlush(dpy);
                        break;
                    }
                    if (point_in_compact_button(ev.xbutton.x, ev.xbutton.y, width)) {
                        press_pending = false;
                        dragging = false;
                        apply_compact(dpy, win, surface, cr, gauges, width, full_h,
                                      &height, &compact, !compact, visible);
                        break;
                    }
                    if (point_in_r_button(ev.xbutton.x, ev.xbutton.y, width) || is_double) {
                        press_pending = false;
                        dragging = false;
                                                open_resources();
                        break;
                    }
                    press_pending = true;
                    press_x = ev.xbutton.x;
                    press_y = ev.xbutton.y;
                    drag_start_root_x = ev.xbutton.x_root;
                    drag_start_root_y = ev.xbutton.y_root;
                    Window child;
                    int wx, wy;
                    XTranslateCoordinates(dpy, win, root, 0, 0, &wx, &wy, &child);
                    drag_win_x = wx; drag_win_y = wy;
                } else if (ev.xbutton.button == Button2) {
                    open_resources();
                } else if (ev.xbutton.button == Button3) {
                    /* right click: quit */
                    g_running = 0;
                }
                break;
            case ButtonRelease:
                if (visible) {
                    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
                }
                if (ev.xbutton.button == Button1) {
                    press_pending = false;
                    dragging = false;
                }
                break;
            case MotionNotify:
                if (press_pending && (ev.xmotion.state & Button1Mask)) {
                    int dx = ev.xmotion.x - press_x;
                    int dy = ev.xmotion.y - press_y;
                    if (!dragging && (abs(dx) + abs(dy) > 3)) dragging = true;
                    if (dragging) {
                        int nx = drag_win_x + (ev.xmotion.x_root - drag_start_root_x);
                        int ny = drag_win_y + (ev.xmotion.y_root - drag_start_root_y);
                        XMoveWindow(dpy, win, nx, ny);
                        XFlush(dpy);
                    }
                }
                break;
            case KeyPress: {
                KeySym ks = XLookupKeysym(&ev.xkey, 0);
                if (ks == XK_Escape) {
                    if (g_set_mapped) {
                        XUnmapWindow(dpy, g_set_win);
                        g_set_mapped = false;
                    } else {
                        XUnmapWindow(dpy, win);
                        visible = false;
                    }
                    XFlush(dpy);
                }
                break;
            }
            case ConfigureNotify:
                /* if window moved/resized externally, keep surface in sync */
                if (ev.xconfigure.width != width || ev.xconfigure.height != height) {
                    /* fixed size; ignore */
                }
                break;
            default:
                break;
            }
        }

        long long now = now_ms();
        if (now >= next_update) {
            update_gauges(gauges);
            if (visible) {
                draw(gauges, width, height, cr, compact);
                cairo_surface_flush(surface);
                XFlush(dpy);
            }
            next_update = now + UPDATE_MS;
        }

        /* Sleep until next event or next update */
        long long wait_ms = next_update - now_ms();
        if (wait_ms < 0) wait_ms = 0;
        if (wait_ms > 200) wait_ms = 200; /* wake periodically for signals */
        struct timeval tv;
        tv.tv_sec = (time_t)(wait_ms / 1000);
        tv.tv_usec = (suseconds_t)((wait_ms % 1000) * 1000);
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(xfd, &fds);
        select(xfd + 1, &fds, NULL, NULL, &tv);
    }

    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    if (lockfd >= 0) close(lockfd);
    return 0;
}
