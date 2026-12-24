// Bottom system bar: network | CPU + RAM | disk, temperature, battery, uptime
// Look: dock ke saath match (glass islands, aurora glow, glowing rings, chips)
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/statvfs.h>
#include <time.h>

#define BAR_H    40
#define CORNER   16
#define RADIUS   18
#define WIN_H    (BAR_H + CORNER)
#define LEFT_W   360
#define MID_W    340
#define RIGHT_W  370
#define HIST     40
#define FONT     "Rubik"

// ---- theme (dock jaisa) ----
#define BAR_ALPHA   0.82   // chhota = zyada transparent, bara = zyada solid
#define COL_TEXT    0xe6e0e9
#define COL_SOFT    0xcac4d0
#define COL_DIM     0x938f99
#define COL_BLUE    0x8ab4fa
#define COL_LAV     0xc6bfff
#define COL_PINK    0xffb1c8
#define COL_MINT    0x7fd6c2
#define COL_RED     0xffb4ab

static int W;
static double cpu, ram, disk, down, up, hist[HIST];
static int temp = -1, bat = -1, bat_chg = 0, sig = -1;
static long uptime_s;
static char iface[32] = "offline";

static long long read_num(const char *path) {
    long long v = -1;
    FILE *f = fopen(path, "r");
    if (f) { if (fscanf(f, "%lld", &v) != 1) v = -1; fclose(f); }
    return v;
}

static void sample(double dt) {
    char line[256], name[32];
    FILE *f;

    // CPU
    static unsigned long long pt, pi;
    unsigned long long v[8] = {0}, total = 0;
    if ((f = fopen("/proc/stat", "r"))) {
        if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                   &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) >= 4) {
            for (int i = 0; i < 8; i++) total += v[i];
            unsigned long long idle = v[3] + v[4];
            if (pt && total > pt) cpu = 1.0 - (double)(idle - pi) / (total - pt);
            pt = total; pi = idle;
        }
        fclose(f);
    }
    memmove(hist, hist + 1, sizeof(double) * (HIST - 1));
    hist[HIST - 1] = cpu;

    // RAM
    long mt = 0, ma = 0;
    if ((f = fopen("/proc/meminfo", "r"))) {
        while (fgets(line, sizeof line, f)) {
            sscanf(line, "MemTotal: %ld", &mt);
            sscanf(line, "MemAvailable: %ld", &ma);
        }
        fclose(f);
        if (mt) ram = 1.0 - (double)ma / mt;
    }

    // default route wala interface
    char now[32] = "offline";
    if ((f = fopen("/proc/net/route", "r"))) {
        unsigned long dest;
        while (fgets(line, sizeof line, f))
            if (sscanf(line, "%31s %lx", name, &dest) == 2 && dest == 0) { strcpy(now, name); break; }
        fclose(f);
    }
    static unsigned long long prx, ptx;
    if (strcmp(now, iface)) { strcpy(iface, now); prx = ptx = 0; }
    down = up = 0;
    if ((f = fopen("/proc/net/dev", "r"))) {
        while (fgets(line, sizeof line, f)) {
            unsigned long long rx, tx;
            char *c = strchr(line, ':');
            if (!c) continue;
            *c = 0;
            if (sscanf(line, "%31s", name) != 1 || strcmp(name, iface)) continue;
            if (sscanf(c + 1, "%llu %*u %*u %*u %*u %*u %*u %*u %llu", &rx, &tx) == 2) {
                if (prx && rx >= prx) down = (rx - prx) / dt;
                if (ptx && tx >= ptx) up = (tx - ptx) / dt;
                prx = rx; ptx = tx;
            }
        }
        fclose(f);
    }
    sig = -1;
    if ((f = fopen("/proc/net/wireless", "r"))) {
        while (fgets(line, sizeof line, f)) {
            double q;
            if (sscanf(line, " %31[^:]: %*s %lf", name, &q) == 2 && !strcmp(name, iface))
                sig = q >= 70 ? 100 : (int)(q * 100 / 70);
        }
        fclose(f);
    }

    struct statvfs s;
    if (!statvfs("/", &s) && s.f_blocks) disk = 1.0 - (double)s.f_bavail / s.f_blocks;

    long long t = read_num("/sys/class/thermal/thermal_zone0/temp");
    temp = t > 0 ? (int)(t / 1000) : -1;
    const char *bn = "BAT0";
    bat = (int)read_num("/sys/class/power_supply/BAT0/capacity");
    if (bat < 0) { bat = (int)read_num("/sys/class/power_supply/BAT1/capacity"); bn = "BAT1"; }
    bat_chg = 0;
    if (bat >= 0) {
        char p[96], st[24] = {0};
        snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", bn);
        if ((f = fopen(p, "r"))) {
            if (fgets(st, sizeof st, f)) {}
            fclose(f);
            bat_chg = !strncmp(st, "Charging", 8) || !strncmp(st, "Full", 4);
        }
    }
    if ((f = fopen("/proc/uptime", "r"))) {
        if (fscanf(f, "%ld", &uptime_s) != 1) uptime_s = 0;
        fclose(f);
    }
}

// ---------------------------------------------------------------- drawing helpers

static void color(cairo_t *cr, unsigned hex, double a) {
    cairo_set_source_rgba(cr, ((hex >> 16) & 255) / 255.0, ((hex >> 8) & 255) / 255.0, (hex & 255) / 255.0, a);
}

static cairo_pattern_t *accent(double x0, double x1, double a) {
    cairo_pattern_t *p = cairo_pattern_create_linear(x0, 0, x1, 0);
    cairo_pattern_add_color_stop_rgba(p, 0.0, 0.54, 0.71, 0.98, a);   // neela
    cairo_pattern_add_color_stop_rgba(p, 0.5, 0.78, 0.75, 1.00, a);   // lavender
    cairo_pattern_add_color_stop_rgba(p, 1.0, 1.00, 0.69, 0.78, a);   // pink
    return p;
}

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > h / 2) r = h / 2;
    cairo_new_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
}

static double text(cairo_t *cr, double x, const char *s, double size, unsigned hex, int bold) {
    cairo_text_extents_t e;
    cairo_select_font_face(cr, FONT, CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    cairo_text_extents(cr, s, &e);
    color(cr, hex, 1);
    cairo_move_to(cr, x, CORNER + BAR_H / 2.0 + size * 0.36);
    cairo_show_text(cr, s);
    return x + e.x_advance;
}

// "CPU" halka + "37%" bold
static double label_value(cairo_t *cr, double x, const char *label, const char *value, unsigned vhex) {
    x = text(cr, x, label, 12, COL_DIM, 0) + 5;
    return text(cr, x, value, 12, vhex, 1);
}

// rounded pill ke andar text (temperature / battery / uptime)
static double chip(cairo_t *cr, double x, const char *s, unsigned hex, int bold) {
    cairo_text_extents_t e;
    cairo_select_font_face(cr, FONT, CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 12);
    cairo_text_extents(cr, s, &e);
    double w = e.x_advance + 18, h = 22, y = CORNER + BAR_H / 2.0 - h / 2;
    rrect(cr, x + 0.5, y + 0.5, w - 1, h - 1, h / 2);
    color(cr, hex, 0.14);
    cairo_fill_preserve(cr);
    color(cr, hex, 0.38);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    text(cr, x + 9, s, 12, hex, bold);
    return x + w;
}

static void separator(cairo_t *cr, double x) {
    cairo_new_path(cr);
    cairo_move_to(cr, x + 0.5, CORNER + 11);
    cairo_line_to(cr, x + 0.5, CORNER + BAR_H - 11);
    color(cr, 0xe6e0e9, 0.10);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void ring(cairo_t *cr, double x, double v, unsigned hex) {
    double y = CORNER + BAR_H / 2.0;
    if (v < 0) v = 0;
    if (v > 1) v = 1;
    if (v > 0.85) hex = COL_RED;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_new_path(cr);
    cairo_set_line_width(cr, 3.5);
    cairo_arc(cr, x, y, 10, 0, 2 * M_PI);
    color(cr, 0xe6e0e9, 0.10);
    cairo_stroke(cr);
    if (v > 0.01) {
        double a0 = -M_PI / 2, a1 = a0 + 2 * M_PI * v;
        cairo_new_path(cr);
        cairo_arc(cr, x, y, 10, a0, a1);
        color(cr, hex, 0.18);               // glow
        cairo_set_line_width(cr, 7);
        cairo_stroke(cr);
        cairo_new_path(cr);
        cairo_arc(cr, x, y, 10, a0, a1);
        color(cr, hex, 1);
        cairo_set_line_width(cr, 3.5);
        cairo_stroke(cr);
    }
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
}

static double speed(cairo_t *cr, double x, double bps, int is_up, unsigned hex) {
    char s[32];
    double y = CORNER + BAR_H / 2.0, d = is_up ? -1 : 1, cx = x + 4.5;
    // glow disc + line arrow
    cairo_new_path(cr);
    cairo_arc(cr, cx, y, 8, 0, 2 * M_PI);
    color(cr, hex, 0.14);
    cairo_fill(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_width(cr, 1.8);
    color(cr, hex, 1);
    cairo_new_path(cr);
    cairo_move_to(cr, cx, y - 4 * d);
    cairo_line_to(cr, cx, y + 4 * d);
    cairo_move_to(cr, cx - 3, y + 1 * d);
    cairo_line_to(cr, cx, y + 4 * d);
    cairo_line_to(cr, cx + 3, y + 1 * d);
    cairo_stroke(cr);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);

    if (bps >= 1048576) snprintf(s, sizeof s, "%.1f MB/s", bps / 1048576);
    else snprintf(s, sizeof s, "%.0f KB/s", bps / 1024);
    text(cr, x + 18, s, 12, COL_TEXT, 0);
    return x + 100;
}

// ---------------------------------------------------------------- glass islands

static void island(cairo_t *cr) {
    cairo_path_t *p = cairo_copy_path(cr);

    // 1) naram shadow (flip ke baad +y = screen par upar, yani bar ka khula kinara)
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_rectangle(cr, 0, 0, W, WIN_H);
    cairo_clip(cr);
    cairo_translate(cr, 0, 2.0);
    cairo_append_path(cr, p);
    const double sw[3] = { 10.0, 6.0, 3.0 };
    const double sa[3] = { 0.05, 0.07, 0.10 };
    for (int i = 0; i < 3; i++) {
        cairo_set_source_rgba(cr, 0, 0, 0, sa[i]);
        cairo_set_line_width(cr, sw[i]);
        cairo_stroke_preserve(cr);
    }
    cairo_restore(cr);

    // 2) glass body
    cairo_new_path(cr);
    cairo_append_path(cr, p);
    cairo_pattern_t *bg = cairo_pattern_create_linear(0, 0, 0, BAR_H);
    cairo_pattern_add_color_stop_rgba(bg, 0.0, 0.055, 0.055, 0.075, BAR_ALPHA);
    cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.118, 0.110, 0.160, BAR_ALPHA);
    cairo_set_source(cr, bg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(bg);

    // 3) rangeen wash, gloss aur inner rim (island ke andar clip)
    cairo_save(cr);
    cairo_clip_preserve(cr);

    cairo_pattern_t *w1 = cairo_pattern_create_radial(0, 0, 0, 0, 0, W * 0.5);
    cairo_pattern_add_color_stop_rgba(w1, 0.0, 0.54, 0.71, 0.98, 0.16);
    cairo_pattern_add_color_stop_rgba(w1, 1.0, 0.54, 0.71, 0.98, 0.0);
    cairo_set_source(cr, w1);
    cairo_paint(cr);
    cairo_pattern_destroy(w1);

    cairo_pattern_t *w2 = cairo_pattern_create_radial(W, 0, 0, W, 0, W * 0.5);
    cairo_pattern_add_color_stop_rgba(w2, 0.0, 1.0, 0.69, 0.78, 0.14);
    cairo_pattern_add_color_stop_rgba(w2, 1.0, 1.0, 0.69, 0.78, 0.0);
    cairo_set_source(cr, w2);
    cairo_paint(cr);
    cairo_pattern_destroy(w2);

    cairo_pattern_t *gl = cairo_pattern_create_linear(0, BAR_H, 0, 0);   // khule kinare par shine
    cairo_pattern_add_color_stop_rgba(gl, 0.0, 1, 1, 1, 0.07);
    cairo_pattern_add_color_stop_rgba(gl, 0.55, 1, 1, 1, 0.0);
    cairo_set_source(cr, gl);
    cairo_paint(cr);
    cairo_pattern_destroy(gl);

    cairo_append_path(cr, p);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.10);
    cairo_set_line_width(cr, 3.0);
    cairo_stroke(cr);
    cairo_restore(cr);

    // 4) aurora glow: naram halo + tez accent line
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_rectangle(cr, 1.5, 1.5, W - 3, WIN_H);   // screen ke kinaron par line na aaye
    cairo_clip(cr);
    cairo_append_path(cr, p);
    const double width[5] = { 13.0, 8.0, 5.0, 3.0, 1.4 };
    const double alpha[5] = { 0.025, 0.045, 0.08, 0.14, 0.90 };
    for (int i = 0; i < 5; i++) {
        cairo_pattern_t *g = accent(0, W, alpha[i]);
        cairo_set_source(cr, g);
        cairo_set_line_width(cr, width[i]);
        cairo_stroke_preserve(cr);
        cairo_pattern_destroy(g);
    }
    cairo_restore(cr);
    cairo_path_destroy(p);
    cairo_new_path(cr);
}

static void backgrounds(cairo_t *cr) {
    double H = BAR_H, s = CORNER, r = RADIUS, c0 = (W - MID_W) / 2, c1 = c0 + MID_W, x0 = W - RIGHT_W;
    cairo_save(cr);
    cairo_translate(cr, 0, WIN_H);
    cairo_scale(cr, 1, -1);                    // top jesi shape, ulti

    cairo_move_to(cr, 0, 0);
    cairo_line_to(cr, 0, H + s);
    cairo_arc(cr, s, H + s, s, M_PI, 1.5 * M_PI);
    cairo_arc_negative(cr, LEFT_W - r, H - r, r, M_PI / 2, 0);
    cairo_arc(cr, LEFT_W + s, s, s, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
    island(cr);

    cairo_arc(cr, c0 - s, s, s, 1.5 * M_PI, 2 * M_PI);
    cairo_arc_negative(cr, c0 + r, H - r, r, M_PI, M_PI / 2);
    cairo_arc_negative(cr, c1 - r, H - r, r, M_PI / 2, 0);
    cairo_arc(cr, c1 + s, s, s, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
    island(cr);

    cairo_arc(cr, x0 - s, s, s, 1.5 * M_PI, 2 * M_PI);
    cairo_arc_negative(cr, x0 + r, H - r, r, M_PI, M_PI / 2);
    cairo_arc(cr, W - s, H + s, s, 1.5 * M_PI, 2 * M_PI);
    cairo_line_to(cr, W, 0);
    cairo_close_path(cr);
    island(cr);
    cairo_restore(cr);
}

// ---------------------------------------------------------------- content

static void draw(cairo_surface_t *xs) {
    char s[64], v[32];
    cairo_t *cr = cairo_create(xs);
    cairo_push_group(cr);
    backgrounds(cr);

    // left: network
    if (sig >= 0) snprintf(s, sizeof s, "Wi-Fi %d%%", sig);
    else snprintf(s, sizeof s, "%.12s", iface);
    chip(cr, 14, s, COL_LAV, 1);
    speed(cr, 130, down, 0, COL_BLUE);
    separator(cr, 226);
    speed(cr, 240, up, 1, COL_PINK);

    // center: CPU (graph) + RAM
    double x = (W - MID_W) / 2 + 24;
    ring(cr, x, cpu, COL_BLUE);
    snprintf(v, sizeof v, "%.0f%%", cpu * 100);
    label_value(cr, x + 18, "CPU", v, COL_TEXT);

    // sparkline: area + line
    double gx = x + 92, gb = CORNER + 32, gt = CORNER + 8;
    cairo_new_path(cr);
    for (int i = 0; i < HIST; i++) {
        double px = gx + i * 2.5, py = gb - (1 + hist[i] * 23);
        if (i == 0) cairo_move_to(cr, px, py); else cairo_line_to(cr, px, py);
    }
    cairo_path_t *line = cairo_copy_path(cr);
    cairo_line_to(cr, gx + (HIST - 1) * 2.5, gb);
    cairo_line_to(cr, gx, gb);
    cairo_close_path(cr);
    cairo_pattern_t *fp = cairo_pattern_create_linear(0, gt, 0, gb);
    cairo_pattern_add_color_stop_rgba(fp, 0.0, 0.54, 0.71, 0.98, 0.38);
    cairo_pattern_add_color_stop_rgba(fp, 1.0, 0.54, 0.71, 0.98, 0.0);
    cairo_set_source(cr, fp);
    cairo_fill(cr);
    cairo_pattern_destroy(fp);
    cairo_new_path(cr);
    cairo_append_path(cr, line);
    cairo_path_destroy(line);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    color(cr, COL_BLUE, 1);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);

    separator(cr, x + 195);
    ring(cr, x + 214, ram, COL_LAV);
    snprintf(v, sizeof v, "%.0f%%", ram * 100);
    label_value(cr, x + 232, "RAM", v, COL_TEXT);

    // right: disk, temperature, battery, uptime
    x = W - RIGHT_W + 22;
    ring(cr, x, disk, COL_PINK);
    snprintf(v, sizeof v, "%.0f%%", disk * 100);
    x = label_value(cr, x + 18, "Disk", v, COL_TEXT) + 14;
    if (temp >= 0) {
        snprintf(s, sizeof s, "%d\xc2\xb0""C", temp);
        x = chip(cr, x, s, temp >= 75 ? COL_RED : COL_MINT, 1) + 6;
    }
    if (bat >= 0) {
        snprintf(s, sizeof s, "%s %d%%", bat_chg ? "Chg" : "Bat", bat);
        x = chip(cr, x, s, (bat <= 20 && !bat_chg) ? COL_RED : (bat_chg ? COL_MINT : COL_LAV), 0) + 6;
    }
    snprintf(s, sizeof s, "Up %ldh %02ldm", uptime_s / 3600, uptime_s / 60 % 60);
    chip(cr, x, s, COL_SOFT, 0);

    cairo_pop_group_to_source(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(xs);
}

int main(void) {
    Display *d = XOpenDisplay(NULL);
    XVisualInfo vi;
    if (!d || !XMatchVisualInfo(d, DefaultScreen(d), 32, TrueColor, &vi)) {
        fprintf(stderr, "my_dock_bottom: display ya 32-bit visual nahin mila\n");
        return 1;
    }
    Window root = DefaultRootWindow(d);
    W = DisplayWidth(d, DefaultScreen(d));
    XSetWindowAttributes a = {0};
    a.colormap = XCreateColormap(d, root, vi.visual, AllocNone);
    Window win = XCreateWindow(d, root, 0, DisplayHeight(d, DefaultScreen(d)) - WIN_H, W, WIN_H, 0,
                               vi.depth, InputOutput, vi.visual,
                               CWBackPixel | CWBorderPixel | CWColormap, &a);

    Atom dock = XInternAtom(d, "_NET_WM_WINDOW_TYPE_DOCK", False);
    XChangeProperty(d, win, XInternAtom(d, "_NET_WM_WINDOW_TYPE", False), XA_ATOM, 32,
                    PropModeReplace, (unsigned char *)&dock, 1);
    Atom st[2] = { XInternAtom(d, "_NET_WM_STATE_ABOVE", False), XInternAtom(d, "_NET_WM_STATE_STICKY", False) };
    XChangeProperty(d, win, XInternAtom(d, "_NET_WM_STATE", False), XA_ATOM, 32,
                    PropModeReplace, (unsigned char *)st, 2);
    unsigned long strut[12] = {0, 0, 0, BAR_H, 0, 0, 0, 0, 0, 0, 0, (unsigned long)W - 1};
    XChangeProperty(d, win, XInternAtom(d, "_NET_WM_STRUT", False), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)strut, 4);
    XChangeProperty(d, win, XInternAtom(d, "_NET_WM_STRUT_PARTIAL", False), XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)strut, 12);

    XRectangle rc[3] = { { 0, CORNER, LEFT_W, BAR_H }, { (W - MID_W) / 2, CORNER, MID_W, BAR_H },
                         { W - RIGHT_W, CORNER, RIGHT_W, BAR_H } };
    XShapeCombineRectangles(d, win, ShapeInput, 0, 0, rc, 3, ShapeSet, Unsorted);
    XSelectInput(d, win, ExposureMask);
    XMapWindow(d, win);
    cairo_surface_t *xs = cairo_xlib_surface_create(d, win, vi.visual, W, WIN_H);

    struct timespec prev = {0}, now;
    for (;;) {
        while (XPending(d)) { XEvent e; XNextEvent(d, &e); }
        clock_gettime(CLOCK_MONOTONIC, &now);
        double dt = (now.tv_sec - prev.tv_sec) + (now.tv_nsec - prev.tv_nsec) / 1e9;
        if (dt >= 1.0) { sample(dt); prev = now; }
        draw(xs);
        XFlush(d);
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(ConnectionNumber(d), &fds);
        struct timeval tv = { 1, 0 };
        select(ConnectionNumber(d) + 1, &fds, NULL, NULL, &tv);
    }
}
