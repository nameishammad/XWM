#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <librsvg/rsvg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <glib.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <math.h>
#include <time.h>
#include <poll.h>

/* ------------------------------------------------------------------ */
/*  Panel look & layout                                                */
/* ------------------------------------------------------------------ */
#define PANEL_HEIGHT   40     // sirf yeh number badlein (32 se 48)
#define GAP_TRIM        0      // barhao = window ka gap kam, ghatao = zyada
#define PANEL_MARGIN    0
// #define PANEL_RADIUS   (PANEL_MARGIN > 0 ? 10 : 0)
#define PANEL_RADIUS    18      // neeche wale gol kone

#define CORNER          16      // Caelestia jese ulte (concave) kone
#define WIN_H           (PANEL_HEIGHT + CORNER)
#define M3_TERTIARY     0xffb1c8 // gradient ka doosra rang
#define EDGE_PAD        10
#define LAUNCHER_W      38
#define SECTION_GAP    8      // keep task icons close to the Rofi launcher
#define TASK_W          42
#define TASK_H          (PANEL_HEIGHT - 6)
#define TASK_GAP       4
#define ICON_SIZE       (PANEL_HEIGHT - 14)
#define BTN_RADIUS     6
#define CLOCK_W         184
#define CLOCK_FORMAT    "%I:%M %p"

// ccmenu button (next to the clock)
#define CCMENU_W        36
#define CC_GAP          8
#define PAGER_TILES     9        // number of fixed-size workspace buttons visible at once
#define PAGER_TILE_W    24
#define PAGER_W         (PAGER_TILE_W * PAGER_TILES)
#define PAGER_GAP       8
#define CCMENU_CMD      "/home/hammad/wm/bottom/cc/blackcc" // command (run through sh -c); put a full path/args here if needed
#define CCMENU_BG_HEX   0x000000 // button background colour

// Launcher icon: leave "" to auto-pick from the icon theme, or force a name
// e.g. "rofi", "start-here-kde", "view-app-grid-symbolic"
// #define LAUNCHER_ICON_NAME "/home/hammad/.local/share/icons/KDE-plasma/apps/scalable/applications-all.svg"
// #define LAUNCHER_ICON_NAME "start-here-kde"
#define LAUNCHER_ICON_NAME    "/home/hammad/.local/share/icons/Sours-Mono-Arrow/apps/scalable/start-here-arch.svg"
// Force one icon theme (e.g. "Papirus-Dark"). "" = auto-detect: the most recently changed
// setting among GTK / KDE / Qt (qt5ct, qt6ct) / xsettingsd / rofi / gsettings wins.
// Can also be forced at run time:   DOCK_ICON_THEME=Papirus-Dark ./my_dock
#define ICON_THEME_OVERRIDE   ""
// 0 = (default) never walk whole icon-theme trees looking for an icon (fast).
// 1 = old behaviour: also walk /usr/share/icons, ~/.local/share/icons, ~/.icons (can freeze the dock).
#define ICON_DEEP_SCAN 0
#define MAX_GROUPS 20
#define MAX_WINDOWS_PER_GROUP 10

#define TASKS_X (EDGE_PAD + LAUNCHER_W + SECTION_GAP)
#define BTN_Y   ((PANEL_HEIGHT - TASK_H) / 2)

// Popup (window list on hover)
#define POPUP_W       250
#define POPUP_ITEM_H  34
#define POPUP_GAP     6
#define POPUP_PAD     12     // transparent margin around the card (room for the shadow)
#define POPUP_INNER   6      // card inner padding

// Material-3 dark palette (Caelestia-style, lavender accent) -- change these to re-theme everything
#define SET_HEX(cr, hex, a) cairo_set_source_rgba((cr), (((hex) >> 16) & 0xff) / 255.0, \
                                                  (((hex) >> 8) & 0xff) / 255.0, \
                                                  ((hex) & 0xff) / 255.0, (a))
#define M3_SURFACE      0x111116
#define M3_SURFACE_HI   0x1e1d26
#define M3_ON_SURFACE      0xe6e0e9   // main text
#define M3_ON_SURF_VAR     0xcac4d0   // secondary text
#define M3_PRIMARY      0xc6bfff
#define M3_ON_PRIMARY   0x1f1750
#define M3_PRIMARY_CONT    0x4f378b   // active task pill
#define M3_SECONDARY_CONT  0x4a4458   // active popup row
#define M3_OUTLINE         0x938f99
#define PANEL_ALPHA     0.82   // chhota = zyada transparent, bara = zyada solid
#define UI_FONT            "Rubik"    // falls back to Sans automatically if not installed

#define SET_ACCENT(cr, a) SET_HEX((cr), M3_PRIMARY, (a))
static cairo_pattern_t *accent_gradient(double x0, double x1, double a);
#define SET_TEXT(cr, a)   SET_HEX((cr), M3_ON_SURFACE, (a))

// hit-test results (>= 0 means task button index)
#define HIT_NONE     -1
#define HIT_LAUNCHER -2
#define HIT_CCMENU   -3
#define HIT_PAGER_BASE -100

typedef struct {
    char *class_name;
    char *icon_path;
    Window windows[MAX_WINDOWS_PER_GROUP];
    int window_count;
} AppGroup;

// Global desktop cache
static GHashTable *desktop_cache = NULL;
// Cache of resolved icon paths per class_name
static GHashTable *icon_resolve_cache = NULL;

// Popup Window state
static Window popup_win = None;
static int hovered_group_idx = -1;      // group whose popup is open
static int hover_item = HIT_NONE;       // item under the pointer (for highlight)
static int current_window_cycle_index[MAX_GROUPS] = {0};
static int popup_visible = 0;
static int popup_geo_x = 0, popup_geo_y = 0, popup_geo_w = 0, popup_geo_h = 0;

/* ------------------------------------------------------------------ */
/*  Spring physics -- all the "liquid" motion is built from these      */
/* ------------------------------------------------------------------ */
typedef struct { double x, v, t; } Spring;   // position, velocity, target

static void spring_snap(Spring *s, double t) { s->x = s->t = t; s->v = 0; }

// Advances one spring; returns 1 while it is still moving.
static int spring_run(Spring *s, double k, double zeta, double dt, double eps) {
    double c = 2.0 * zeta * sqrt(k);
    const int N = 4;
    double h = dt / N;
    for (int i = 0; i < N; i++) {
        double a = k * (s->t - s->x) - c * s->v;
        s->v += a * h;
        s->x += s->v * h;
    }
    if (fabs(s->t - s->x) < eps && fabs(s->v) < eps * 8.0) {
        s->x = s->t;
        s->v = 0;
        return 0;
    }
    return 1;
}

// A "liquid" pill: left and right edges are separate springs. The leading edge is
// stiff, the trailing edge is soft, so the blob stretches while it travels and
// then snaps back together like a drop of water.
typedef struct { Spring l, r; int dir; int init; } Liquid;

static void liquid_snap(Liquid *p, double L, double R) {
    spring_snap(&p->l, L);
    spring_snap(&p->r, R);
    p->init = 1;
    p->dir = 0;
}

static void liquid_target(Liquid *p, double L, double R) {
    if (!p->init) { liquid_snap(p, L, R); return; }
    if (fabs(L - p->l.t) < 0.5 && fabs(R - p->r.t) < 0.5) return;
    double dc = (L + R) - (p->l.x + p->r.x);
    p->dir = (dc > 0) ? 1 : -1;
    p->l.t = L;
    p->r.t = R;
}

static int liquid_run(Liquid *p, double dt) {
    const double KF = 560, KS = 170;
    int right = (p->dir >= 0);
    // keep the TARGET at least 8 px wide too. Otherwise a pill that was never targeted yet
    // (target 0..0) is clamped to 8 px below, never reaches its target, reports "busy"
    // forever and the dock repaints at 60 fps all day, even when nothing moves.
    if (p->r.t < p->l.t + 8) p->r.t = p->l.t + 8;
    int m1 = spring_run(&p->l, right ? KS : KF, right ? 0.92 : 0.60, dt, 0.05);
    int m2 = spring_run(&p->r, right ? KF : KS, right ? 0.60 : 0.92, dt, 0.05);
    if (p->r.x < p->l.x + 8) p->r.x = p->l.x + 8;
    return m1 | m2;
}

static double mix(double a, double b, double t) { return a + (b - a) * t; }

static void set_mix(cairo_t *cr, unsigned c0, unsigned c1, double t, double a) {
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    cairo_set_source_rgba(cr,
        mix(((c0 >> 16) & 0xff) / 255.0, ((c1 >> 16) & 0xff) / 255.0, t),
        mix(((c0 >> 8) & 0xff) / 255.0,  ((c1 >> 8) & 0xff) / 255.0,  t),
        mix((c0 & 0xff) / 255.0,         (c1 & 0xff) / 255.0,         t), a);
}

static void set_font(cairo_t *cr, double size, int bold) {
    cairo_select_font_face(cr, UI_FONT, CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
}

// ---- animation state ----
static Liquid g_active_pill;                 // highlight behind the focused task
static Liquid g_hover_pill;                  // hover "state layer" that follows the pointer
static Liquid g_pager_pill;                  // active workspace blob
static Spring g_hover_y0, g_hover_y1;        // hover pill top / bottom
static Spring g_hover_a, g_active_a;         // fade of hover / active pills
static Spring g_task_scale[MAX_GROUPS];      // hover magnification
static Spring g_task_lift[MAX_GROUPS];       // hover lift / click hop
static Spring g_task_jelly[MAX_GROUPS];      // click squash & stretch
static Spring g_task_ind[MAX_GROUPS];        // running-indicator width
static Spring g_launch_scale;
static Spring g_left_w;                      // left island ki width (spring se phailti hai)
static Spring g_popup_anim;                  // popup open/close 0..1
static Spring g_row_y, g_row_a;              // popup hover row pill

static void anim_init(void) {
    for (int i = 0; i < MAX_GROUPS; i++) spring_snap(&g_task_scale[i], 1.0);
    spring_snap(&g_launch_scale, 1.0);
}

// Panel window
static Window dock_win = None;
static cairo_surface_t *dock_surface = NULL;
static cairo_t *dock_cr = NULL;
static int g_dock_x = 0, g_dock_y = 0, g_dock_w = 0;
static int g_screen_width = 0, g_screen_height = 0, g_screen = 0;
static Display *g_display = NULL;
static XVisualInfo g_vinfo;

static int desktop_count(void);
static double left_width(int n);

// Windows can disappear between reading _NET_CLIENT_LIST and querying them.
// Without this, Xlib's default handler exit()s the whole dock on BadWindow.
static int x_error_handler(Display *d, XErrorEvent *e) {
    if (e->error_code == BadWindow) return 0;   // dead window: harmless
    char buf[128];
    XGetErrorText(d, e->error_code, buf, sizeof buf);
    fprintf(stderr, "my_dock: X error: %s (opcode %d)\n", buf, e->request_code);
    return 0;
}

static int get_pager_width() {
    int total = desktop_count();
    int visible = (total < PAGER_TILES) ? total : PAGER_TILES;
    return visible * PAGER_TILE_W;
}

// Click "jelly": a velocity kick on the springs makes the icon squash, hop and wobble.
void trigger_icon_bounce(int group_idx) {
    if (group_idx < 0 || group_idx >= MAX_GROUPS) return;
    g_task_jelly[group_idx].v = 4.2;
    g_task_lift[group_idx].v = 70.0;
}

// Returns 1 if the point lies inside the popup (including the small gap above the panel,
// so the pointer can travel from the panel up into the popup without closing it)
int point_in_popup(int root_x, int root_y) {
    if (!popup_visible) return 0;
    return root_x >= popup_geo_x && root_x <= popup_geo_x + popup_geo_w &&
           root_y >= popup_geo_y - POPUP_GAP && root_y <= popup_geo_y + popup_geo_h;
}

static int task_x(int idx) {
    return TASKS_X + idx * (TASK_W + TASK_GAP);
}

static int ccmenu_x(int panel_w) {
    // Menu button is to the RIGHT of the clock, as requested.
    return panel_w - EDGE_PAD - CCMENU_W;
}

static int clock_x(int panel_w) {
    return (panel_w - CLOCK_W) / 2;              // clock ab bilkul beech mein
}

static int task_limit(int panel_w) {
    return clock_x(panel_w) - 2 * CORNER - EDGE_PAD - 8;
}

// static int pager_x(int panel_w) {
//     return clock_x(panel_w) - PAGER_GAP - PAGER_W;
// }
static int pager_x(int panel_w) {
    return ccmenu_x(panel_w) - PAGER_GAP - get_pager_width();
}

static Atom net_current_desktop_atom = None;
static Atom net_number_desktops_atom = None;
static int pager_first = 0; // first workspace shown in the fixed-width pager

static unsigned long root_cardinal(Display *display, Atom prop, unsigned long fallback) {
    if (prop == None) return fallback;
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = NULL;
    unsigned long result = fallback;
    if (XGetWindowProperty(display, DefaultRootWindow(display), prop, 0, 1, False,
                           XA_CARDINAL, &actual_type, &actual_format, &nitems,
                           &bytes_after, &data) == Success && data && nitems && actual_format == 32) {
        result = *(unsigned long *)data;
    }
    if (data) XFree(data);
    return result;
}

static int current_desktop(void) {
    return (int)root_cardinal(g_display, net_current_desktop_atom, 0);
}

static int desktop_count(void) {
    unsigned long n = root_cardinal(g_display, net_number_desktops_atom, PAGER_TILES);
    if (n < 1) n = 1;
    if (n > 32) n = 32;
    return (int)n;
}

static void switch_desktop(int index) {
    if (!g_display || net_current_desktop_atom == None) return;
    XEvent e;
    memset(&e, 0, sizeof(e));
    e.xclient.type = ClientMessage;
    e.xclient.window = DefaultRootWindow(g_display);
    e.xclient.message_type = net_current_desktop_atom;
    e.xclient.format = 32;
    e.xclient.data.l[0] = index;
    e.xclient.data.l[1] = CurrentTime;
    XSendEvent(g_display, DefaultRootWindow(g_display), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &e);
    XFlush(g_display);
}

// static int pager_hit_test(int x) {
//     int px = pager_x(g_dock_w);
//     if (x < px || x >= px + PAGER_W) return HIT_NONE;
//
//     int total = desktop_count();
//     int slot = (x - px) / PAGER_TILE_W;
//     if (slot < 0 || slot >= PAGER_TILES) return HIT_NONE;
//     if (pager_first + slot >= total) return HIT_NONE;
//     return HIT_PAGER_BASE - slot; // encode visible slot, not desktop index
// }

static int pager_hit_test(int x) {
    int px = pager_x(g_dock_w);
    if (x < px || x >= px + get_pager_width()) return HIT_NONE;

    int total = desktop_count();
    int slot = (x - px) / PAGER_TILE_W;
    if (slot < 0 || slot >= PAGER_TILES) return HIT_NONE;
    if (pager_first + slot >= total) return HIT_NONE;
    return HIT_PAGER_BASE - slot; // encode visible slot, not desktop index
}

// Which item of the panel is at (x, y) in panel-local coordinates
static int hit_test(int x, int y, int group_count) {
    if (y < 0 || y >= PANEL_HEIGHT) return HIT_NONE;
    if (x >= EDGE_PAD && x < EDGE_PAD + LAUNCHER_W) return HIT_LAUNCHER;
    int ccx = ccmenu_x(g_dock_w);
    if (x >= ccx && x < ccx + CCMENU_W) return HIT_CCMENU;
    int phit = pager_hit_test(x);
    if (phit != HIT_NONE) return phit;
    if (x >= TASKS_X && x < task_limit(g_dock_w)) {
        int idx = (x - TASKS_X) / (TASK_W + TASK_GAP);
        if (idx < group_count) return idx;
    }
    return HIT_NONE;
}

static void free_groups(AppGroup *groups, int count) {
    if (!groups) return;
    for (int i = 0; i < count; i++) {
        free(groups[i].class_name);
        free(groups[i].icon_path);
    }
    free(groups);
}

// Draws a rounded-rectangle path
void rounded_rect_path(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > w / 2.0) r = w / 2.0;
    if (r > h / 2.0) r = h / 2.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

void draw_app_grid_icon(cairo_t *cr, double x, double y, double size, double r, double g, double b, double a) {
    int cols = 3, rows = 3;
    double margin = size * 0.16;
    double gap = size * 0.10;
    double cell = (size - margin * 2 - gap * (cols - 1)) / cols;
    double dot_r = cell / 2.0;

    cairo_set_source_rgba(cr, r, g, b, a);
    for (int row = 0; row < rows; row++) {
        for (int col = 0; col < cols; col++) {
            double cx = x + margin + dot_r + col * (cell + gap);
            double cy = y + margin + dot_r + row * (cell + gap);
            cairo_arc(cr, cx, cy, dot_r, 0, 2 * M_PI);
            cairo_fill(cr);
        }
    }
}

void activate_window(Display *display, Window win) {
    Atom net_active = XInternAtom(display, "_NET_ACTIVE_WINDOW", False);
    XEvent xev;
    memset(&xev, 0, sizeof(xev));
    xev.type = ClientMessage;
    xev.xclient.window = win;
    xev.xclient.message_type = net_active;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = 2;
    xev.xclient.data.l[1] = CurrentTime;

    XSendEvent(display, DefaultRootWindow(display), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &xev);
    XRaiseWindow(display, win);
    XSetInputFocus(display, win, RevertToParent, CurrentTime);

    if (dock_win != None) {
        XRaiseWindow(display, dock_win);
    }

    if (popup_visible && popup_win != None) {
        XRaiseWindow(display, popup_win);
    }

    XFlush(display);
}

char* get_window_title(Display *display, Window win) {
    Atom net_wm_name = XInternAtom(display, "_NET_WM_NAME", False);
    Atom actual_type;
    int actual_format;
    unsigned long nitems, bytes_after;
    unsigned char *prop = NULL;

    if (XGetWindowProperty(display, win, net_wm_name, 0, 1024, False,
        XInternAtom(display, "UTF8_STRING", False),
                           &actual_type, &actual_format, &nitems, &bytes_after, &prop) == Success && prop) {
        char *title = strdup((char *)prop);
    XFree(prop);
    return title;
                           }

                           char *wm_name = NULL;
                           if (XFetchName(display, win, &wm_name) && wm_name) {
                               char *title = strdup(wm_name);
                               XFree(wm_name);
                               return title;
                           }

                           return strdup("Window");
}

char* get_window_class(Display *display, Window window) {
    XClassHint *class_hint = XAllocClassHint();
    char *class_name = NULL;

    if (XGetClassHint(display, window, class_hint)) {
        if (class_hint->res_class) {
            class_name = strdup(class_hint->res_class);
        }
        if (class_hint->res_name)  XFree(class_hint->res_name);
        if (class_hint->res_class) XFree(class_hint->res_class);
    }
    XFree(class_hint);
    return class_name;
}

int file_exists(const char *path) {
    return path && g_file_test(path, G_FILE_TEST_EXISTS);
}

static Window get_active_window(Display *display) {
    Atom net_active = XInternAtom(display, "_NET_ACTIVE_WINDOW", False);
    Atom actual_type;
    int actual_format;
    unsigned long nitems, bytes_after;
    unsigned char *prop = NULL;
    Window active = None;

    if (XGetWindowProperty(display, DefaultRootWindow(display), net_active, 0, 1, False,
                           XA_WINDOW, &actual_type, &actual_format, &nitems, &bytes_after,
                           &prop) == Success && prop) {
        if (nitems == 1 && actual_format == 32) active = *(Window *)prop;
        XFree(prop);
    }
    return active;
}

static int group_has_window(const AppGroup *g, Window w) {
    if (w == None) return 0;
    for (int i = 0; i < g->window_count; i++) {
        if (g->windows[i] == w) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/*  Window-list popup (glass card, spring open/close, liquid row pill) */
/* ------------------------------------------------------------------ */
#define POPUP_ROW_GAP 4
#define POPUP_ROW_H   (POPUP_ITEM_H - POPUP_ROW_GAP)
#define POPUP_CARD_R  20

static char  *popup_titles[MAX_WINDOWS_PER_GROUP];
static int    popup_is_active[MAX_WINDOWS_PER_GROUP];
static int    popup_count = 0;
static int    popup_hover_row = -1;
static int    popup_mapped = 0;
static double popup_anchor_x = 0;

static int popup_row_at(int y) {
    int rel = y - POPUP_PAD - POPUP_INNER;
    if (rel < 0) return -1;
    int row = rel / POPUP_ITEM_H;
    return (row < popup_count) ? row : -1;
}

static void popup_set_hover_row(int row) {
    if (row == popup_hover_row) return;
    popup_hover_row = row;
    if (row < 0) { g_row_a.t = 0.0; return; }
    double ty = POPUP_PAD + POPUP_INNER + row * POPUP_ITEM_H;
    if (g_row_a.x < 0.03) spring_snap(&g_row_y, ty);   // appear in place, then glide
    g_row_y.t = ty;
    g_row_a.t = 1.0;
}

static void draw_soft_shadow(cairo_t *cr, double x, double y, double w, double h,
                             double r, int spread, double per_layer) {
    for (int i = spread; i >= 1; i--) {
        rounded_rect_path(cr, x - i, y - i + spread * 0.35, w + 2 * i, h + 2 * i, r + i);
        cairo_set_source_rgba(cr, 0, 0, 0, per_layer);
        cairo_fill(cr);
    }
}

static void popup_render(void) {
    if (!popup_win || !popup_mapped || popup_count <= 0) return;
    Display *display = g_display;
    int ww = popup_geo_w, wh = popup_geo_h;

    cairo_surface_t *buf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ww, wh);
    cairo_t *cr = cairo_create(buf);

    double p = g_popup_anim.x;
    double alpha = p * 1.6;
    if (alpha < 0) alpha = 0;
    if (alpha > 1) alpha = 1;
    double sc = 0.78 + 0.22 * p;
    double cw = ww - 2.0 * POPUP_PAD, ch = wh - 2.0 * POPUP_PAD;
    double cx0 = POPUP_PAD, cy0 = POPUP_PAD;
    double ax = popup_anchor_x, ay = cy0;       // grows out of the icon it belongs to

    cairo_translate(cr, ax, ay - (1.0 - p) * 10.0);
    cairo_scale(cr, sc, sc);
    cairo_translate(cr, -ax, -ay);
    cairo_push_group(cr);

    draw_soft_shadow(cr, cx0, cy0, cw, ch, POPUP_CARD_R, POPUP_PAD - 2, 0.04);

    // card body
    rounded_rect_path(cr, cx0 + 0.5, cy0 + 0.5, cw - 1, ch - 1, POPUP_CARD_R);
    cairo_pattern_t *bg = cairo_pattern_create_linear(0, cy0, 0, cy0 + ch);
    cairo_pattern_add_color_stop_rgba(bg, 0.0, 0.110, 0.104, 0.145, 0.90);
    cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.067, 0.067, 0.086, 0.92);
    cairo_set_source(cr, bg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(bg);

    cairo_pattern_t *rim = accent_gradient(cx0, cx0 + cw, 0.55);   // dock jaisi neela-lavender-pink rim
    cairo_set_source(cr, rim);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    cairo_pattern_destroy(rim);

    double rx = cx0 + POPUP_INNER, rw = cw - 2.0 * POPUP_INNER;

    // active rows
    for (int i = 0; i < popup_count; i++) {
        if (!popup_is_active[i]) continue;
        double ry = POPUP_PAD + POPUP_INNER + i * POPUP_ITEM_H;
        rounded_rect_path(cr, rx, ry, rw, POPUP_ROW_H, POPUP_ROW_H / 2.0);
        cairo_pattern_t *ar = cairo_pattern_create_linear(rx, 0, rx + rw, 0);
        cairo_pattern_add_color_stop_rgba(ar, 0.0, 0.40, 0.33, 0.70, 0.80);
        cairo_pattern_add_color_stop_rgba(ar, 1.0, 0.55, 0.30, 0.52, 0.80);
        cairo_set_source(cr, ar);
        cairo_fill_preserve(cr);
        cairo_pattern_destroy(ar);
        SET_ACCENT(cr, 0.30);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
    }

    // liquid hover pill that glides between rows
    if (g_row_a.x > 0.01) {
        rounded_rect_path(cr, rx, g_row_y.x, rw, POPUP_ROW_H, POPUP_ROW_H / 2.0);
        SET_TEXT(cr, 0.10 * g_row_a.x);
        cairo_fill(cr);
    }

    set_font(cr, 12.5, 0);
    for (int i = 0; i < popup_count; i++) {
        double ry = POPUP_PAD + POPUP_INNER + i * POPUP_ITEM_H;
        double mid = ry + POPUP_ROW_H / 2.0;
        int act = popup_is_active[i];

        if (act) SET_ACCENT(cr, 1.0); else SET_HEX(cr, M3_ON_SURF_VAR, 0.45);
        cairo_arc(cr, rx + 14, mid, act ? 3.2 : 2.6, 0, 2 * M_PI);
        cairo_fill(cr);

        if (act) SET_TEXT(cr, 1.0); else SET_HEX(cr, M3_ON_SURF_VAR, 0.95);
        cairo_move_to(cr, rx + 26, mid + 4.4);
        cairo_show_text(cr, popup_titles[i] ? popup_titles[i] : "");
    }

    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
    cairo_destroy(cr);
    cairo_surface_flush(buf);

    cairo_surface_t *xs = cairo_xlib_surface_create(display, popup_win, g_vinfo.visual, ww, wh);
    cairo_t *xc = cairo_create(xs);
    cairo_set_operator(xc, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(xc, buf, 0, 0);
    cairo_paint(xc);
    cairo_destroy(xc);
    cairo_surface_flush(xs);
    cairo_surface_destroy(xs);
    cairo_surface_destroy(buf);
    XFlush(display);
}

// Called once per frame from the main loop.
static void popup_tick(double dt) {
    static int prev_moving = 0;
    if (!popup_mapped) return;
    int m = spring_run(&g_popup_anim, 380, 0.62, dt, 0.002);
    m |= spring_run(&g_row_y, 700, 0.78, dt, 0.05);
    m |= spring_run(&g_row_a, 420, 1.0, dt, 0.004);

    if (g_popup_anim.t == 0.0 && g_popup_anim.x < 0.015) {   // fully closed
        XUnmapWindow(g_display, popup_win);
        XFlush(g_display);
        popup_mapped = 0;
        spring_snap(&g_popup_anim, 0.0);
        prev_moving = 0;
        return;
    }
    if (m || prev_moving) popup_render();
    prev_moving = m;
}

// center_x / panel_y are absolute (root) coordinates of the hovered task button / panel top
void show_popup(Display *display, int screen, int center_x, int panel_y, AppGroup *group) {
    (void)screen;
    if (!group || group->window_count == 0) return;
    int n = group->window_count;

    // snapshot the titles once; the card is redrawn from this every frame
    for (int i = 0; i < MAX_WINDOWS_PER_GROUP; i++) { g_free(popup_titles[i]); popup_titles[i] = NULL; }
    Window active = get_active_window(display);
    for (int i = 0; i < n; i++) {
        char *raw = get_window_title(display, group->windows[i]);
        char *title = g_utf8_make_valid(raw ? raw : "", -1);
        free(raw);
        if (g_utf8_strlen(title, -1) > 28) {
            char *end = g_utf8_offset_to_pointer(title, 27);
            char *cut = g_strdup_printf("%.*s…", (int)(end - title), title);
            g_free(title);
            title = cut;
        }
        popup_titles[i] = title;
        popup_is_active[i] = (group->windows[i] == active);
    }
    popup_count = n;

    int card_w = POPUP_W;
    int card_h = 2 * POPUP_INNER + n * POPUP_ITEM_H - POPUP_ROW_GAP;
    int ww = card_w + 2 * POPUP_PAD, wh = card_h + 2 * POPUP_PAD;

    int popup_x = center_x - ww / 2;
    int popup_y = panel_y;              // panel_y = bar ka neeche wala kinara
    if (popup_x < 0) popup_x = 0;
    if (popup_x + ww > g_screen_width) popup_x = g_screen_width - ww;

    popup_anchor_x = center_x - popup_x;
    if (popup_anchor_x < POPUP_PAD + 24) popup_anchor_x = POPUP_PAD + 24;
    if (popup_anchor_x > ww - POPUP_PAD - 24) popup_anchor_x = ww - POPUP_PAD - 24;

    popup_geo_x = popup_x;
    popup_geo_y = popup_y;
    popup_geo_w = ww;
    popup_geo_h = wh;
    popup_visible = 1;

    popup_hover_row = -1;
    spring_snap(&g_row_a, 0.0);

    if (!popup_win) {
        XSetWindowAttributes attrs;
        attrs.override_redirect = True;
        attrs.background_pixel = 0;
        attrs.border_pixel = 0;
        attrs.colormap = XCreateColormap(display, DefaultRootWindow(display), g_vinfo.visual, AllocNone);

        popup_win = XCreateWindow(
            display, DefaultRootWindow(display),
            popup_x, popup_y, ww, wh, 0,
            g_vinfo.depth, InputOutput, g_vinfo.visual,
            CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap, &attrs
        );

        Atom wm_type = XInternAtom(display, "_NET_WM_WINDOW_TYPE", False);
        Atom wm_tooltip = XInternAtom(display, "_NET_WM_WINDOW_TYPE_TOOLTIP", False);
        XChangeProperty(display, popup_win, wm_type, XA_ATOM, 32,
                        PropModeReplace, (unsigned char *)&wm_tooltip, 1);

        Atom net_wm_state = XInternAtom(display, "_NET_WM_STATE", False);
        Atom state_above = XInternAtom(display, "_NET_WM_STATE_ABOVE", False);
        XChangeProperty(display, popup_win, net_wm_state, XA_ATOM, 32,
                        PropModeReplace, (unsigned char *)&state_above, 1);

        XSelectInput(display, popup_win,
                     ExposureMask | ButtonPressMask | LeaveWindowMask | PointerMotionMask);
    } else {
        XMoveResizeWindow(display, popup_win, popup_x, popup_y, ww, wh);
    }

    if (!popup_mapped) {
        spring_snap(&g_popup_anim, 0.0);   // fresh open: grow from nothing
        popup_mapped = 1;
    }
    g_popup_anim.t = 1.0;                  // (re)opening while closing just reverses the spring

    XMapRaised(display, popup_win);
    XRaiseWindow(display, popup_win);
    popup_render();
    XFlush(display);
}

void hide_popup(Display *display) {
    (void)display;
    if (popup_mapped) g_popup_anim.t = 0.0;     // animate out; popup_tick unmaps when finished
    popup_set_hover_row(-1);
    hovered_group_idx = -1;
    popup_visible = 0;
}


/* ------------------------------------------------------------------ */
/*  Icon theme lookup (follows rofi / GTK / KDE icon theme)            */
/* ------------------------------------------------------------------ */

typedef struct {
    char *subdir;
    int size, min, max, scale;
    int scalable;
} ThemeDir;

typedef struct {
    char *path;          // <base>/<theme>
    GPtrArray *dirs;     // ThemeDir*
} ThemeInstance;

typedef struct {
    GPtrArray *instances; // one per icon base dir that contains this theme
    char **inherits;
} ThemeInfo;

static GHashTable *theme_cache = NULL;
static char *current_theme_name = NULL;
static guint64 theme_last_sig = 0;

// launcher icon cache (reset when the icon theme changes)
static char *g_launcher_icon_path = NULL;
static int   g_launcher_icon_resolved = 0;

// "/a/b/foo.svg" -> "foo", "foo.png" -> "foo", "org.kde.app" stays as is
static char *icon_stem(const char *s) {
    char *base = g_path_get_basename(s);
    static const char *exts[] = { ".svg", ".svgz", ".png", ".xpm" };
    for (size_t i = 0; i < G_N_ELEMENTS(exts); i++) {
        size_t bl = strlen(base), el = strlen(exts[i]);
        if (bl > el && g_str_has_suffix(base, exts[i])) { base[bl - el] = '\0'; break; }
    }
    return base;
}

static GPtrArray *get_theme_bases(void) {
    static GPtrArray *bases = NULL;
    if (bases) return bases;
    bases = g_ptr_array_new();
    g_ptr_array_add(bases, g_build_filename(g_get_home_dir(), ".icons", NULL));
    g_ptr_array_add(bases, g_build_filename(g_get_user_data_dir(), "icons", NULL));
    const char * const *sys = g_get_system_data_dirs();
    for (; sys && *sys; sys++) {
        g_ptr_array_add(bases, g_build_filename(*sys, "icons", NULL));
    }
    return bases;
}

// Themes without a usable index.theme (hand-made / minimal icon packs such as
// <theme>/apps/scalable/foo.svg): walk the folders and guess the sizes.
static void scan_theme_tree(ThemeInstance *inst, const char *rel, int depth) {
    char *full = rel[0] ? g_build_filename(inst->path, rel, NULL) : g_strdup(inst->path);
    DIR *dir = opendir(full);
    g_free(full);
    if (!dir) return;

    int has_icons = 0;
    GPtrArray *subs = g_ptr_array_new_with_free_func(g_free);
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char *p = rel[0] ? g_build_filename(inst->path, rel, ent->d_name, NULL)
                         : g_build_filename(inst->path, ent->d_name, NULL);
        if (g_file_test(p, G_FILE_TEST_IS_DIR)) g_ptr_array_add(subs, g_strdup(ent->d_name));
        else if (g_str_has_suffix(ent->d_name, ".svg") || g_str_has_suffix(ent->d_name, ".png")) has_icons = 1;
        g_free(p);
    }
    closedir(dir);

    if (has_icons && rel[0]) {
        ThemeDir *d = g_new0(ThemeDir, 1);
        d->subdir = g_strdup(rel);
        d->scale = 1;
        if (strstr(rel, "scalable")) {
            d->scalable = 1;
            d->size = ICON_SIZE;
            d->min = 1;
            d->max = 512;
        } else {
            int size = 0;
            for (const char *c = rel; *c; c++) {
                if (isdigit((unsigned char)*c)) { size = atoi(c); break; }
            }
            if (size <= 0) size = 48;
            d->size = d->min = d->max = size;
        }
        g_ptr_array_add(inst->dirs, d);
    }

    if (depth < 4) {
        for (guint i = 0; i < subs->len; i++) {
            const char *sub = g_ptr_array_index(subs, i);
            char *child = rel[0] ? g_build_filename(rel, sub, NULL) : g_strdup(sub);
            scan_theme_tree(inst, child, depth + 1);
            g_free(child);
        }
    }
    g_ptr_array_free(subs, TRUE);
}

static ThemeInfo *load_theme(const char *name) {
    if (!theme_cache) theme_cache = g_hash_table_new(g_str_hash, g_str_equal);

    ThemeInfo *info = g_hash_table_lookup(theme_cache, name);
    if (info) return info;

    info = g_new0(ThemeInfo, 1);
    info->instances = g_ptr_array_new();
    GPtrArray *bases = get_theme_bases();

    for (guint b = 0; b < bases->len; b++) {
        char *theme_path = g_build_filename(g_ptr_array_index(bases, b), name, NULL);
        if (!g_file_test(theme_path, G_FILE_TEST_IS_DIR)) {
            g_free(theme_path);
            continue;
        }

        char *index_path = g_build_filename(theme_path, "index.theme", NULL);
        GKeyFile *kf = g_key_file_new();
        int have_index = g_key_file_load_from_file(kf, index_path, G_KEY_FILE_NONE, NULL);

        if (have_index && !info->inherits) {
            info->inherits = g_key_file_get_string_list(kf, "Icon Theme", "Inherits", NULL, NULL);
        }

        ThemeInstance *inst = g_new0(ThemeInstance, 1);
        inst->path = theme_path;
        inst->dirs = g_ptr_array_new();

        const char *keys[] = { "Directories", "ScaledDirectories" };
        for (int k = 0; have_index && k < 2; k++) {
            gsize n = 0;
            char **list = g_key_file_get_string_list(kf, "Icon Theme", keys[k], &n, NULL);
            for (gsize i = 0; list && i < n; i++) {
                if (!g_key_file_has_group(kf, list[i])) continue;

                int size = g_key_file_get_integer(kf, list[i], "Size", NULL);
                if (size <= 0) continue;

                ThemeDir *d = g_new0(ThemeDir, 1);
                d->subdir = g_strdup(list[i]);
                d->size = size;

                d->scale = g_key_file_get_integer(kf, list[i], "Scale", NULL);
                if (d->scale < 1) d->scale = 1;

                char *type = g_key_file_get_string(kf, list[i], "Type", NULL);
                d->scalable = (type && g_ascii_strcasecmp(type, "Scalable") == 0);
                g_free(type);

                GError *err = NULL;
                d->min = g_key_file_get_integer(kf, list[i], "MinSize", &err);
                if (err) { g_clear_error(&err); d->min = size; }
                d->max = g_key_file_get_integer(kf, list[i], "MaxSize", &err);
                if (err) { g_clear_error(&err); d->max = size; }

                g_ptr_array_add(inst->dirs, d);
            }
            g_strfreev(list);
        }

        // no index.theme (or it lists nothing usable): guess the layout from the folders
        if (inst->dirs->len == 0) scan_theme_tree(inst, "", 0);

        g_ptr_array_add(info->instances, inst);
        g_free(index_path);
        g_key_file_free(kf);
    }

    g_hash_table_insert(theme_cache, g_strdup(name), info);
    return info;
}

static int theme_exists(const char *name) {
    return name && name[0] && load_theme(name)->instances->len > 0;
}

static int theme_dir_distance(const ThemeDir *d, int target) {
    if (d->scalable) {
        int mn = d->min * d->scale, mx = d->max * d->scale;
        if (target < mn) return mn - target;
        if (target > mx) return target - mx;
        return 0;
    }
    int size = d->size * d->scale;
    int dist = abs(size - target);
    if (size < target) dist += 2;   // prefer downscaling over upscaling
    return dist;
}

static char *search_theme_instance(const ThemeInstance *inst, const char *icon, int target) {
    static const char *exts[] = { ".svg", ".png" };
    int best_score = G_MAXINT;
    char *best = NULL;

    for (guint i = 0; i < inst->dirs->len; i++) {
        const ThemeDir *d = g_ptr_array_index(inst->dirs, i);
        int score = theme_dir_distance(d, target) * 2 + (d->scalable ? 0 : 1);
        if (score >= best_score) continue;

        for (int e = 0; e < 2; e++) {
            char *p = g_strdup_printf("%s/%s/%s%s", inst->path, d->subdir, icon, exts[e]);
            if (g_file_test(p, G_FILE_TEST_IS_REGULAR)) {
                g_free(best);
                best = p;
                best_score = score;
                break;
            }
            g_free(p);
        }
    }
    return best;
}

static char *find_in_theme(const char *theme, const char *icon, int target, int depth) {
    if (depth > 5 || !theme_exists(theme)) return NULL;
    ThemeInfo *info = load_theme(theme);

    for (guint i = 0; i < info->instances->len; i++) {
        char *r = search_theme_instance(g_ptr_array_index(info->instances, i), icon, target);
        if (r) return r;
    }
    for (int i = 0; info->inherits && info->inherits[i]; i++) {
        if (strcmp(info->inherits[i], theme) == 0) continue;
        char *r = find_in_theme(info->inherits[i], icon, target, depth + 1);
        if (r) return r;
    }
    return NULL;
}

// --- which theme is the user using? -------------------------------------

static char *strip_quotes(const char *s) {
    char *t = g_strdup(s);
    g_strstrip(t);
    size_t len = strlen(t);
    while (len > 0 && (t[len - 1] == '"' || t[len - 1] == '\'' || t[len - 1] == ';')) t[--len] = '\0';
    char *start = t;
    while (*start == '"' || *start == '\'') start++;
    char *out = g_strdup(start);
    g_free(t);
    return out;
}

// rofi's own icon-theme option (only listed uncommented in -dump-config when it is set)
// Reads ~/.config/rofi/config.rasi directly. (It used to spawn `rofi -dump-config`, which
// costs 100-300 ms of dock freeze every time it ran.)
static char *theme_from_rofi(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return NULL;

    char line[512];
    char *result = NULL;
    while (fgets(line, sizeof(line), fp)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (p[0] == '/' || p[0] == '*') continue;           // // and /* comments
        char *k = strstr(p, "icon-theme:");
        if (!k) continue;
        k += 11;
        char *semi = strchr(k, ';');
        if (semi) *semi = '\0';
        result = strip_quotes(k);
        break;
    }
    fclose(fp);
    if (result && !result[0]) { g_free(result); result = NULL; }
    return result;
}

static char *theme_from_keyfile(const char *path, const char *group, const char *key) {
    GKeyFile *kf = g_key_file_new();
    char *val = NULL;
    if (g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) {
        val = g_key_file_get_string(kf, group, key, NULL);
    }
    g_key_file_free(kf);
    if (val) {
        char *clean = strip_quotes(val);
        g_free(val);
        val = clean;
    }
    return val;
}

static char *theme_from_gtkrc2(void) {
    char *path = g_build_filename(g_get_home_dir(), ".gtkrc-2.0", NULL);
    FILE *fp = fopen(path, "r");
    g_free(path);
    if (!fp) return NULL;

    char line[512];
    char *result = NULL;
    while (fgets(line, sizeof(line), fp)) {
        char *p = strstr(line, "gtk-icon-theme-name");
        if (!p) continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        result = strip_quotes(eq + 1);
        break;
    }
    fclose(fp);
    return result;
}

// Spawns `gsettings` (blocking, ~30-80 ms), so it is cached per dconf-file mtime and
// only called when dconf could actually be the newest theme source.
static char *theme_from_gsettings(time_t dconf_mtime) {
    static time_t cached_mtime = -1;
    static char *cached_val = NULL;
    if (cached_mtime == dconf_mtime) return cached_val ? g_strdup(cached_val) : NULL;

    char *result = NULL;
    FILE *fp = popen("gsettings get org.gnome.desktop.interface icon-theme 2>/dev/null", "r");
    if (fp) {
        char line[256];
        if (fgets(line, sizeof(line), fp)) result = strip_quotes(line);
        pclose(fp);
    }
    g_free(cached_val);
    cached_val = result ? g_strdup(result) : NULL;
    cached_mtime = dconf_mtime;
    return result;
}

static char *theme_from_xsettingsd(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) return NULL;
    char line[512];
    char *result = NULL;
    while (fgets(line, sizeof(line), fp)) {
        const char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#') continue;
        char *p = strstr(line, "Net/IconThemeName");
        if (!p) continue;
        result = strip_quotes(p + strlen("Net/IconThemeName"));
        break;
    }
    fclose(fp);
    return result;
}

// Files that can carry the icon-theme setting. Index == index into the values in detect_icon_theme().
#define THEME_SRC_COUNT 9
static GPtrArray *theme_watch_files(void) {
    static GPtrArray *w = NULL;
    if (w) return w;
    w = g_ptr_array_new();
    const char *cfg  = g_get_user_config_dir();
    const char *home = g_get_home_dir();
    g_ptr_array_add(w, g_build_filename(cfg, "gtk-3.0", "settings.ini", NULL));        // 0 gtk3
    g_ptr_array_add(w, g_build_filename(cfg, "gtk-4.0", "settings.ini", NULL));        // 1 gtk4
    g_ptr_array_add(w, g_build_filename(cfg, "kdeglobals", NULL));                     // 2 KDE
    g_ptr_array_add(w, g_build_filename(cfg, "qt5ct", "qt5ct.conf", NULL));            // 3 qt5ct
    g_ptr_array_add(w, g_build_filename(cfg, "qt6ct", "qt6ct.conf", NULL));            // 4 qt6ct
    g_ptr_array_add(w, g_build_filename(home, ".gtkrc-2.0", NULL));                    // 5 gtk2
    g_ptr_array_add(w, g_build_filename(cfg, "xsettingsd", "xsettingsd.conf", NULL));  // 6 xsettingsd
    g_ptr_array_add(w, g_build_filename(cfg, "rofi", "config.rasi", NULL));            // 7 rofi
    g_ptr_array_add(w, g_build_filename(cfg, "dconf", "user", NULL));                  // 8 gsettings/dconf
    return w;
}

static time_t file_mtime(const char *path) {
    struct stat st;
    return (path && stat(path, &st) == 0) ? st.st_mtime : 0;
}

static guint64 theme_watch_signature(void) {
    GPtrArray *w = theme_watch_files();
    guint64 sig = 0;
    for (guint i = 0; i < w->len; i++)
        sig += (guint64)file_mtime(g_ptr_array_index(w, i)) * (i + 1);
    return sig;
}

// Pick the icon theme the user applied: whichever settings source changed most recently
// (and names a theme that is really installed). Always returns a newly allocated name.
static char *detect_icon_theme(void) {
    const char *forced = ICON_THEME_OVERRIDE;
    if (!forced[0]) forced = g_getenv("DOCK_ICON_THEME");
    if (forced && forced[0]) {
        if (theme_exists(forced)) return g_strdup(forced);
        fprintf(stderr, "my_dock: forced icon theme '%s' not found, auto-detecting\n", forced);
    }

    GPtrArray *w = theme_watch_files();
    char *val[THEME_SRC_COUNT] = { NULL };
    val[0] = theme_from_keyfile(g_ptr_array_index(w, 0), "Settings", "gtk-icon-theme-name");
    val[1] = theme_from_keyfile(g_ptr_array_index(w, 1), "Settings", "gtk-icon-theme-name");
    val[2] = theme_from_keyfile(g_ptr_array_index(w, 2), "Icons", "Theme");
    val[3] = theme_from_keyfile(g_ptr_array_index(w, 3), "Appearance", "icon_theme");
    val[4] = theme_from_keyfile(g_ptr_array_index(w, 4), "Appearance", "icon_theme");
    val[5] = theme_from_gtkrc2();
    val[6] = theme_from_xsettingsd(g_ptr_array_index(w, 6));

    int best = -1;
    time_t best_t = -1;
    for (int i = 0; i < THEME_SRC_COUNT; i++) {
        time_t t = file_mtime(g_ptr_array_index(w, i));
        // Same result as before (a source only wins if it is strictly newer than the best so
        // far), but the slow sources are only evaluated when they could actually win.
        if (i == 7 && t > best_t) val[7] = theme_from_rofi(g_ptr_array_index(w, 7));
        if (i == 8 && t > best_t) val[8] = theme_from_gsettings(t);
        int ok = val[i] && val[i][0] && theme_exists(val[i]);
        fprintf(stderr, "my_dock:   theme source %d: %-20s %s (mtime %ld)\n", i,
                val[i] && val[i][0] ? val[i] : "-", ok ? "ok" : (val[i] && val[i][0] ? "NOT INSTALLED" : ""), (long)t);
        if (ok && t > best_t) { best = i; best_t = t; }
    }

    char *result = (best >= 0) ? g_strdup(val[best]) : g_strdup("hicolor");
    for (int i = 0; i < THEME_SRC_COUNT; i++) g_free(val[i]);
    return result;
}

static const char *get_current_theme(void) {
    if (current_theme_name) return current_theme_name;
    theme_last_sig = theme_watch_signature();
    current_theme_name = detect_icon_theme();
    fprintf(stderr, "my_dock: icon theme = %s\n", current_theme_name);
    return current_theme_name;
}

// Cheap (a few stat() calls). Returns 1 when the user switched icon theme since the last
// call; all icon caches are already dropped then, so the caller only has to redraw.
static gboolean theme_entry_is_empty(gpointer k, gpointer v, gpointer d) {
    (void)k; (void)d;
    return ((ThemeInfo *)v)->instances->len == 0;
}

int icon_theme_check_changed(void) {
    if (!current_theme_name) return 0;
    guint64 sig = theme_watch_signature();
    if (sig == theme_last_sig) return 0;
    theme_last_sig = sig;
    // forget only "theme not installed" answers, so a freshly installed theme is noticed
    if (theme_cache) g_hash_table_foreach_remove(theme_cache, theme_entry_is_empty, NULL);

    char *fresh = detect_icon_theme();
    if (strcmp(fresh, current_theme_name) == 0) {
        g_free(fresh);
        return 0;
    }
    if (theme_cache) g_hash_table_remove_all(theme_cache);   // theme really changed: re-read index.theme files (tiny leak, rare)

    fprintf(stderr, "my_dock: icon theme changed: %s -> %s\n", current_theme_name, fresh);
    g_free(current_theme_name);
    current_theme_name = fresh;

    if (icon_resolve_cache) g_hash_table_remove_all(icon_resolve_cache);
    g_free(g_launcher_icon_path);
    g_launcher_icon_path = NULL;
    g_launcher_icon_resolved = 0;
    return 1;
}

// Current theme + the themes it inherits from. No hicolor, no other themes.
char *find_icon_in_theme_only(const char *icon_name, int size) {
    if (!icon_name || !icon_name[0]) return NULL;
    return find_in_theme(get_current_theme(), icon_name, size, 0);
}

// Look an icon up in the current theme (+ inherited themes + hicolor)
char *find_icon_in_current_theme(const char *icon_name, int size) {
    if (!icon_name || !icon_name[0]) return NULL;
    const char *theme = get_current_theme();

    char *r = find_icon_in_theme_only(icon_name, size);
    if (!r && strcmp(theme, "hicolor") != 0) r = find_in_theme("hicolor", icon_name, size, 0);
    return r;
}

char* find_icon_recursive(const char *root_dir, const char *icon_name, int depth) {
    if (!root_dir || depth > 6) return NULL;

    DIR *dir = opendir(root_dir);
    if (!dir) return NULL;

    struct dirent *entry;
    char *result = NULL;
    char *subdirs[256];
    int subdir_count = 0;

    const char *extensions[] = {".svg", ".png", ".xpm"};

    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') continue;

        char *full_path = g_build_filename(root_dir, entry->d_name, NULL);
        struct stat st;
        if (stat(full_path, &st) != 0) {
            g_free(full_path);
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            if (subdir_count < 256) {
                subdirs[subdir_count++] = full_path;
            } else {
                g_free(full_path);
            }
            continue;
        }

        for (size_t e = 0; e < sizeof(extensions)/sizeof(extensions[0]); e++) {
            char *target = g_strdup_printf("%s%s", icon_name, extensions[e]);
            if (strcmp(entry->d_name, target) == 0) {
                g_free(target);
                result = full_path;
                break;
            }
            g_free(target);
        }

        if (result) break;
        g_free(full_path);
    }
    closedir(dir);

    if (!result) {
        for (int i = 0; i < subdir_count; i++) {
            if (!result) {
                result = find_icon_recursive(subdirs[i], icon_name, depth + 1);
            }
            g_free(subdirs[i]);
        }
    } else {
        for (int i = 0; i < subdir_count; i++) g_free(subdirs[i]);
    }

    return result;
}

static char* find_icon_in_system_impl(const char *icon_name);

char* find_icon_in_system(const char *icon_name) {
    if (!icon_name) return NULL;
    char *r = find_icon_in_system_impl(icon_name);
    if (r) return r;

    // "Icon=foo.png" / absolute path that no longer exists: retry by plain name
    char *stem = icon_stem(icon_name);
    if (strcmp(stem, icon_name) != 0) r = find_icon_in_system_impl(stem);
    g_free(stem);
    return r;
}

static char* find_icon_in_system_impl(const char *icon_name) {
    if (!icon_name) return NULL;

    if (icon_name[0] == '/' && file_exists(icon_name)) {
        return strdup(icon_name);
    }

    if (strstr(icon_name, ".")) {
        if (file_exists(icon_name)) {
            return strdup(icon_name);
        }
    }

    // Follow the current icon theme first (rofi icon-theme / GTK / KDE)
    {
        char *themed = find_icon_in_current_theme(icon_name, ICON_SIZE);
        if (themed) return themed;
    }

    const char *extensions[] = {".svg", ".png", ".xpm", ""};

    const char *dirs[] = {
        "/usr/local/share/icons/hicolor/scalable/apps",
        "/usr/local/share/icons/hicolor/48x48/apps",
        "/usr/local/share/icons/hicolor/256x256/apps",
        "/usr/local/share/icons/hicolor/128x128/apps",
        "/usr/local/share/icons/hicolor/64x64/apps",
        "/usr/local/share/icons/hicolor/32x32/apps",
        "/usr/local/share/icons/hicolor/24x24/apps",
        "/usr/local/share/icons/hicolor/22x22/apps",
        "/usr/local/share/icons/hicolor/16x16/apps",
        "/usr/local/share/icons",
        "/usr/local/share/pixmaps",
        "/usr/local/pixmaps",
        "/usr/local/icons",
        "/usr/share/icons/hicolor/scalable/apps",
        "/usr/share/icons/hicolor/48x48/apps",
        "/usr/share/icons/hicolor/256x256/apps",
        "/usr/share/icons/hicolor/128x128/apps",
        "/usr/share/icons/hicolor/64x64/apps",
        "/usr/share/icons/hicolor/32x32/apps",
        "/usr/share/icons/hicolor/24x24/apps",
        "/usr/share/icons/hicolor/22x22/apps",
        "/usr/share/icons/hicolor/16x16/apps",
        "/usr/share/icons/Adwaita/scalable/apps",
        "/usr/share/icons/Papirus/scalable/apps",
        "/usr/share/pixmaps",
        "/usr/share/icons",
        "/opt/icons",
        "/opt/share/icons",
        "/opt/share/pixmaps",
        "/opt/share/apps/icons"
    };

    char *local_icon_dir = g_build_filename(g_get_home_dir(), ".local/share/icons", NULL);
    char *local_apps_dir = g_build_filename(g_get_home_dir(), ".local/share/applications", NULL);
    char *local_pixmaps = g_build_filename(g_get_home_dir(), ".local/share/pixmaps", NULL);
    char *local_icons = g_build_filename(g_get_home_dir(), ".icons", NULL);

    const char *user_dirs[] = {
        local_icon_dir,
        local_apps_dir,
        local_pixmaps,
        local_icons,
        NULL
    };

    for (size_t d = 0; user_dirs[d]; d++) {
        for (size_t e = 0; e < sizeof(extensions)/sizeof(extensions[0]); e++) {
            char *full_path = g_strdup_printf("%s/%s%s", user_dirs[d], icon_name, extensions[e]);
            if (file_exists(full_path)) {
                g_free(local_icon_dir);
                g_free(local_apps_dir);
                g_free(local_pixmaps);
                g_free(local_icons);
                return full_path;
            }
            g_free(full_path);
        }
    }

    g_free(local_icon_dir);
    g_free(local_apps_dir);
    g_free(local_pixmaps);
    g_free(local_icons);

    for (size_t d = 0; d < sizeof(dirs)/sizeof(dirs[0]); d++) {
        for (size_t e = 0; e < sizeof(extensions)/sizeof(extensions[0]); e++) {
            char *full_path = g_strdup_printf("%s/%s%s", dirs[d], icon_name, extensions[e]);
            if (file_exists(full_path)) {
                return full_path;
            }
            g_free(full_path);
        }
    }

    // Last-resort walk. Only the SMALL roots are walked by default: walking every icon
    // theme under /usr/share/icons (60k+ files) froze the whole dock for ~15 s per unknown
    // app, and it ran once for every name guess. Themes are already searched properly above.
    const char *recursive_roots[] = {
        "/usr/share/pixmaps",
        "/usr/local/share/pixmaps",
        "/opt/icons",
        "/opt/share/icons",
#if ICON_DEEP_SCAN
        "/usr/share/icons",
        "/usr/local/share/icons",
#endif
    };
    char *user_icons_1 = g_build_filename(g_get_home_dir(), ".local/share/icons", NULL);
    char *user_icons_2 = g_build_filename(g_get_home_dir(), ".icons", NULL);

    char *found = NULL;
    for (size_t d = 0; d < sizeof(recursive_roots)/sizeof(recursive_roots[0]); d++) {
        found = find_icon_recursive(recursive_roots[d], icon_name, 0);
        if (found) break;
    }
#if ICON_DEEP_SCAN
    if (!found) found = find_icon_recursive(user_icons_1, icon_name, 0);
    if (!found) found = find_icon_recursive(user_icons_2, icon_name, 0);
#endif

    g_free(user_icons_1);
    g_free(user_icons_2);
    if (found) return found;

    return NULL;
}

void scan_desktop_directory(const char *dir_path, GHashTable *cache) {
    if (!dir_path) return;

    DIR *dir = opendir(dir_path);
    if (!dir) return;

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        char *filename = entry->d_name;
        if (!g_str_has_suffix(filename, ".desktop")) continue;

        char *full_path = g_build_filename(dir_path, filename, NULL);
        GKeyFile *key_file = g_key_file_new();

        if (g_key_file_load_from_file(key_file, full_path, G_KEY_FILE_NONE, NULL)) {
            char *exec = g_key_file_get_string(key_file, "Desktop Entry", "Exec", NULL);
            char *icon = g_key_file_get_string(key_file, "Desktop Entry", "Icon", NULL);
            char *name = g_key_file_get_string(key_file, "Desktop Entry", "Name", NULL);
            char *wm_class = g_key_file_get_string(key_file, "Desktop Entry", "StartupWMClass", NULL);

            if (wm_class && icon) {
                g_hash_table_insert(cache, g_strdup(wm_class), g_strdup(icon));
                char *wm_class_lower = g_utf8_strdown(wm_class, -1);
                g_hash_table_insert(cache, wm_class_lower, g_strdup(icon));
            }
            g_free(wm_class);

            if (exec && icon) {
                char *exec_first = strdup(exec);
                char *space = strchr(exec_first, ' ');
                if (space) *space = '\0';

                char *basename = g_path_get_basename(filename);
                char *dot = strrchr(basename, '.');
                if (dot) *dot = '\0';

                g_hash_table_insert(cache, g_strdup(exec_first), g_strdup(icon));
                g_hash_table_insert(cache, g_strdup(basename), g_strdup(icon));

                char *exec_lower = g_utf8_strdown(exec_first, -1);
                g_hash_table_insert(cache, exec_lower, g_strdup(icon));

                char *base_lower = g_utf8_strdown(basename, -1);
                g_hash_table_insert(cache, base_lower, g_strdup(icon));

                if (name) {
                    char *name_lower = g_utf8_strdown(name, -1);
                    g_hash_table_insert(cache, name_lower, g_strdup(icon));
                    g_hash_table_insert(cache, g_strdup(name), g_strdup(icon));
                    g_free(name);
                }

                g_free(exec_first);
                g_free(basename);
            }

            g_free(exec);
            g_free(icon);
            g_key_file_free(key_file);
        }
        g_free(full_path);
    }
    closedir(dir);
}

void build_desktop_cache() {
    if (desktop_cache) {
        g_hash_table_destroy(desktop_cache);
    }

    desktop_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

    char *local_desktop_dir = g_build_filename(g_get_home_dir(), ".local/share/applications", NULL);
    scan_desktop_directory(local_desktop_dir, desktop_cache);
    g_free(local_desktop_dir);

    const char *desktop_dirs[] = {
        "/usr/share/applications",
        "/usr/local/share/applications",
        "/usr/local/applications",
        "/opt/share/applications",
        "/opt/applications",
        "/usr/share/apps",
        "/usr/local/share/apps",
        "/var/lib/snapd/desktop/applications",
        NULL
    };

    for (size_t i = 0; desktop_dirs[i]; i++) {
        scan_desktop_directory(desktop_dirs[i], desktop_cache);
    }
}

char* get_icon_from_desktop(const char *class_name) {
    if (!class_name || !desktop_cache) return NULL;

    char *icon = g_hash_table_lookup(desktop_cache, class_name);
    if (icon) return g_strdup(icon);

    char *lower = g_utf8_strdown(class_name, -1);
    icon = g_hash_table_lookup(desktop_cache, lower);
    g_free(lower);
    if (icon) return g_strdup(icon);

    char *variations[6];
    int count = 0;

    char *no_suffix = g_strdup(class_name);
    char *suffixes[] = {"-bin", "-main", "-app", "-client", "-server", NULL};
    for (int i = 0; suffixes[i]; i++) {
        char *found = strstr(no_suffix, suffixes[i]);
        if (found) {
            *found = '\0';
            break;
        }
    }
    variations[count++] = no_suffix;

    char *no_prefix = g_strdup(class_name);
    char *prefixes[] = {"lib", "org.", "com.", "net.", "io.", NULL};
    for (int i = 0; prefixes[i]; i++) {
        if (g_str_has_prefix(no_prefix, prefixes[i])) {
            char *new = g_strdup(no_prefix + strlen(prefixes[i]));
            g_free(no_prefix);
            no_prefix = new;
            break;
        }
    }
    variations[count++] = no_prefix;

    char *with_spaces = g_strdup(class_name);
    for (char *p = with_spaces; *p; p++) {
        if (*p == '_' || *p == '-') *p = ' ';
    }
    variations[count++] = with_spaces;

    for (int i = 0; i < count; i++) {
        if (variations[i]) {
            char *var_lower = g_utf8_strdown(variations[i], -1);
            icon = g_hash_table_lookup(desktop_cache, var_lower);
            if (icon) {
                g_free(var_lower);
                for (int j = 0; j < count; j++) g_free(variations[j]);
                return g_strdup(icon);
            }
            g_free(var_lower);

            char *capitalized = g_strdup(variations[i]);
            if (capitalized[0]) capitalized[0] = toupper(capitalized[0]);
            icon = g_hash_table_lookup(desktop_cache, capitalized);
            g_free(capitalized);
            if (icon) {
                for (int j = 0; j < count; j++) g_free(variations[j]);
                return g_strdup(icon);
            }
        }
    }

    for (int i = 0; i < count; i++) {
        if (variations[i]) g_free(variations[i]);
    }

    return NULL;
}

static char *lookup_icon_name(const char *name, int themed_only) {
    return themed_only ? find_icon_in_theme_only(name, ICON_SIZE) : find_icon_in_system(name);
}

static char* resolve_icon_path_for_class_pass(const char *class_name, int themed_only) {
    char *path = NULL;

    if (!desktop_cache) {
        build_desktop_cache();
    }

    char *desktop_icon = get_icon_from_desktop(class_name);
    if (desktop_icon) {
        if (themed_only) {
            // pass 1: ask the current theme for this icon by name (even if .desktop has a full path)
            char *stem = icon_stem(desktop_icon);
            path = find_icon_in_theme_only(stem, ICON_SIZE);
            g_free(stem);
        } else {
            if (desktop_icon[0] == '/') {
                if (file_exists(desktop_icon)) {
                    return desktop_icon;
                }
            }
            path = find_icon_in_system(desktop_icon);
        }
        g_free(desktop_icon);
        if (path) return path;
    }

    path = lookup_icon_name(class_name, themed_only);
    if (path) return path;

    char *lower_class = g_utf8_strdown(class_name, -1);
    path = lookup_icon_name(lower_class, themed_only);
    if (path) {
        g_free(lower_class);
        return path;
    }
    g_free(lower_class);

    char *variations[10];
    int var_count = 0;

    variations[var_count++] = g_strdup_printf("%s-icon", class_name);
    variations[var_count++] = g_strdup_printf("%s-logo", class_name);
    if (!themed_only) variations[var_count++] = g_strdup_printf("%s-symbolic", class_name);

    char *no_sep = g_strdup(class_name);
    for (char *p = no_sep; *p; p++) {
        if (*p == ' ' || *p == '-' || *p == '_') {
            memmove(p, p+1, strlen(p));
            p--;
        }
    }
    variations[var_count++] = no_sep;

    for (int i = 0; i < var_count; i++) {
        if (variations[i]) {
            char *lower_var = g_utf8_strdown(variations[i], -1);
            path = lookup_icon_name(lower_var, themed_only);
            g_free(lower_var);
            if (path) {
                for (int j = 0; j < var_count; j++) g_free(variations[j]);
                return path;
            }
        }
    }

    for (int i = 0; i < var_count; i++) {
        if (variations[i]) g_free(variations[i]);
    }

    const char *special_cases[][2] = {
        {"wezterm", "org.wezfurlong.wezterm"},
        {"kitty", "kitty"},
        {"code", "code"},
        {"discord", "discord"},
        {"firefox", "firefox"},
        {"chrome", "google-chrome"},
        {"chromium", "chromium"},
        {"brave", "brave-browser"},
        {"thunderbird", "thunderbird"},
        {"vlc", "vlc"},
        {"spotify", "spotify"},
        {"steam", "steam"},
        {"obs", "obs-studio"},
        {"gimp", "gimp"},
        {"inkscape", "inkscape"},
        {"libreoffice", "libreoffice"},
        {"terminal", "terminal"},
        {"alacritty", "Alacritty"},
        {"foot", "foot"},
        {"st", "st"},
        {"nvim", "neovim"},
        {"vim", "gvim"},
        {"emacs", "emacs"},
        {"geany", "geany"},
        {"gedit", "gedit"},
        {"nano", "nano"},
        {"htop", "htop"}
    };

    char *lower_check = g_utf8_strdown(class_name, -1);

    for (size_t i = 0; i < sizeof(special_cases)/sizeof(special_cases[0]); i++) {
        if (strstr(lower_check, special_cases[i][0])) {
            path = lookup_icon_name(special_cases[i][1], themed_only);
            if (path) {
                g_free(lower_check);
                return path;
            }
        }
    }
    g_free(lower_check);

    if (themed_only) return NULL;   // pass 1 only looks at the current theme

    const char *icon_themes[] = {
        "Papirus", "Adwaita", "oxygen", "gnome", "breeze",
        "elementary", "Numix", "Mint-X", "Mint-Y", "hicolor"
    };

    for (size_t i = 0; i < sizeof(icon_themes)/sizeof(icon_themes[0]); i++) {
        char *theme_path = g_strdup_printf("/usr/share/icons/%s/scalable/apps/%s.svg",
                                           icon_themes[i], class_name);
        if (file_exists(theme_path)) {
            return theme_path;
        }
        g_free(theme_path);

        theme_path = g_strdup_printf("/usr/share/icons/%s/48x48/apps/%s.png",
                                     icon_themes[i], class_name);
        if (file_exists(theme_path)) {
            return theme_path;
        }
        g_free(theme_path);

        char *lower_name = g_utf8_strdown(class_name, -1);
        theme_path = g_strdup_printf("/usr/share/icons/%s/scalable/apps/%s.svg",
                                     icon_themes[i], lower_name);
        g_free(lower_name);
        if (file_exists(theme_path)) {
            return theme_path;
        }
        g_free(theme_path);
    }

    return NULL;
}


// 1) look for the app icon (all name guesses) in the CURRENT icon theme first,
// 2) only then fall back to .desktop absolute paths, hicolor and any other theme.
static char* resolve_icon_path_for_class_uncached(const char *class_name) {
    char *p = resolve_icon_path_for_class_pass(class_name, 1);
    if (!p) p = resolve_icon_path_for_class_pass(class_name, 0);
    return p;
}

char* get_icon_path_for_class(const char *class_name) {
    if (!class_name) return NULL;

    if (!icon_resolve_cache) {
        icon_resolve_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    }

    gpointer cached = g_hash_table_lookup(icon_resolve_cache, class_name);
    if (cached) {
        const char *cached_str = (const char *)cached;
        return cached_str[0] ? g_strdup(cached_str) : NULL;
    }

    char *resolved = resolve_icon_path_for_class_uncached(class_name);

    g_hash_table_insert(icon_resolve_cache, g_strdup(class_name),
                        g_strdup(resolved ? resolved : ""));

    return resolved;
}


AppGroup* get_grouped_apps(Display *display, int *group_count) {
    Atom actual_type;
    int actual_format;
    unsigned long nitems, bytes_after;
    unsigned char *prop = NULL;

    Atom client_list = XInternAtom(display, "_NET_CLIENT_LIST", True);
    Window root = DefaultRootWindow(display);

    *group_count = 0;
    if (client_list == None) return NULL;

    if (XGetWindowProperty(display, root, client_list, 0, 1024, False,
        XA_WINDOW, &actual_type, &actual_format,
        &nitems, &bytes_after, &prop) != Success || !prop) {
        return NULL;
        }

        Window *windows = (Window *)prop;
    AppGroup *groups = calloc(MAX_GROUPS, sizeof(AppGroup));
    int g_count = 0;

    for (unsigned long i = 0; i < nitems; i++) {
        XWindowAttributes attrs;
        if (!XGetWindowAttributes(display, windows[i], &attrs)) continue;
        if (attrs.map_state != IsViewable) continue;
        if (attrs.width < 50 || attrs.height < 50) continue;

        char *class_name = get_window_class(display, windows[i]);
        if (!class_name) continue;

        int found_idx = -1;
        for (int j = 0; j < g_count; j++) {
            if (strcasecmp(groups[j].class_name, class_name) == 0) {
                found_idx = j;
                break;
            }
        }

        if (found_idx != -1) {
            if (groups[found_idx].window_count < MAX_WINDOWS_PER_GROUP) {
                groups[found_idx].windows[groups[found_idx].window_count++] = windows[i];
            }
            free(class_name);
        } else if (g_count < MAX_GROUPS) {
            groups[g_count].class_name = class_name;
            groups[g_count].icon_path = get_icon_path_for_class(class_name);
            groups[g_count].windows[0] = windows[i];
            groups[g_count].window_count = 1;
            g_count++;
        } else {
            free(class_name);
        }
    }

    XFree(prop);
    *group_count = g_count;
    return groups;
}

void launch_rofi() {
    pid_t pid = fork();
    // if (pid == 0) {
    //     execlp("rofi", "rofi", "-show", "drun", "-display-drun", "Apps", NULL);
    //     exit(0);
    // }
    if (pid == 0) {
        execlp("/home/hammad/wm/apps-launcher/apps-launcher.sh", "apps-launcher", (char *)NULL);
        _exit(127);
    }
    // if (pid == 0) {
    //     execl("/bin/bash",
    //           "bash",
    //           "/home/hammad/wm/apps-launcher/apps-launcher.sh",
    //           (char *)NULL);
    //
    //     perror("apps-launcher");
    //     _exit(127);
    // }
}

// Icons are decoded once and cached, so 60 fps animation does not re-parse SVGs every frame.
typedef struct { RsvgHandle *svg; cairo_surface_t *img; } IconEntry;
static GHashTable *g_icon_cache = NULL;

static void icon_entry_free(gpointer p) {
    IconEntry *e = p;
    if (e->svg) g_object_unref(e->svg);
    if (e->img) cairo_surface_destroy(e->img);
    free(e);
}

static IconEntry *icon_cache_get(const char *path) {
    if (!g_icon_cache)
        g_icon_cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, icon_entry_free);
    IconEntry *e = g_hash_table_lookup(g_icon_cache, path);
    if (e) return e;

    e = calloc(1, sizeof(*e));
    if (g_str_has_suffix(path, ".png") || g_str_has_suffix(path, ".xpm")) {
        e->img = cairo_image_surface_create_from_png(path);
        if (cairo_surface_status(e->img) != CAIRO_STATUS_SUCCESS) {
            cairo_surface_destroy(e->img);
            e->img = NULL;
        }
    } else {
        GError *error = NULL;
        e->svg = rsvg_handle_new_from_file(path, &error);
        if (error) {
            g_error_free(error);
            if (e->svg) { g_object_unref(e->svg); e->svg = NULL; }
        }
    }
    g_hash_table_insert(g_icon_cache, g_strdup(path), e);
    return e;
}

void draw_icon(cairo_t *cr, const char *icon_path, double x, double y, double width, double height) {
    if (!file_exists(icon_path)) return;
    IconEntry *e = icon_cache_get(icon_path);

    if (e->img) {
        int img_w = cairo_image_surface_get_width(e->img);
        int img_h = cairo_image_surface_get_height(e->img);
        cairo_save(cr);
        cairo_translate(cr, x, y);
        cairo_scale(cr, width / img_w, height / img_h);
        cairo_set_source_surface(cr, e->img, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_restore(cr);
    } else if (e->svg) {
        RsvgRectangle viewport = { .x = x, .y = y, .width = width, .height = height };
        cairo_save(cr);
        rsvg_handle_render_document(e->svg, cr, &viewport, NULL);
        cairo_restore(cr);
    }
}


/* ------------------------------------------------------------------ */
/*  Launcher icon + ccmenu launcher                                    */
/* ------------------------------------------------------------------ */

// Launcher icon: first from the current icon theme, then from anywhere on the system
char* get_rofi_icon_path() {
    const char *rofi_names[] = {
        "view-app-grid-symbolic",
        "view-grid-symbolic",
        "org.gnome.Software",
        "gnome-panel-launcher",
        "system-search-symbolic",
        "system-search",
        "launcher-program",
        "preferences-system-search",
        "rofi",
        "rofi-symbolic",
        "search",
        "search-symbolic",
        "application-x-executable",
        "applications-other",
        "applications",
        "start-here"
    };
    const size_t n = sizeof(rofi_names) / sizeof(rofi_names[0]);

    if (LAUNCHER_ICON_NAME[0]) {
        char *path = NULL;
        if (LAUNCHER_ICON_NAME[0] == '/') {
            // full path given: let the active theme override it (same icon name), keep the file as fallback
            char *stem = icon_stem(LAUNCHER_ICON_NAME);
            path = find_icon_in_theme_only(stem, 24);
            g_free(stem);
            if (!path && file_exists(LAUNCHER_ICON_NAME)) path = g_strdup(LAUNCHER_ICON_NAME);
        } else {
            path = find_icon_in_current_theme(LAUNCHER_ICON_NAME, 24);
            if (!path) path = find_icon_in_system(LAUNCHER_ICON_NAME);
        }
        if (path) return path;
    }

    for (size_t i = 0; i < n; i++) {            // pass 1: follow the icon theme
        char *path = find_icon_in_current_theme(rofi_names[i], 24);
        if (path) return path;
    }
    for (size_t i = 0; i < n; i++) {            // pass 2: any icon on the system
        char *path = find_icon_in_system(rofi_names[i]);
        if (path) return path;
    }
    return NULL;
}

void launch_ccmenu() {
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        execl("/bin/sh", "sh", "-c", CCMENU_CMD, (char *)NULL);
        _exit(127);
    }
}

/* ------------------------------------------------------------------ */
/*  Painting                                                           */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/*  Animation targets (where every liquid pill / spring wants to be)   */
/* ------------------------------------------------------------------ */

// Rectangle of a hit-test item in panel coordinates (used by the hover pill)
static int item_rect(int item, int visible, double *x, double *y, double *w, double *h) {
    if (item == HIT_LAUNCHER) { *x = EDGE_PAD; *y = BTN_Y; *w = LAUNCHER_W; *h = TASK_H; return 1; }
    if (item == HIT_CCMENU)   { *x = ccmenu_x(g_dock_w); *y = BTN_Y; *w = CCMENU_W; *h = TASK_H; return 1; }
    if (item <= HIT_PAGER_BASE && item > HIT_PAGER_BASE - PAGER_TILES) {
        int slot = HIT_PAGER_BASE - item;
        *x = pager_x(g_dock_w) + slot * PAGER_TILE_W + 2;
        *y = BTN_Y + 7; *w = PAGER_TILE_W - 4; *h = TASK_H - 14;
        return 1;
    }
    if (item >= 0 && item < visible) { *x = task_x(item); *y = BTN_Y; *w = TASK_W; *h = TASK_H; return 1; }
    return 0;
}

static void update_anim_targets(AppGroup *groups, int visible, Window active) {
    // hover pill
    double hx, hy, hw, hh;
    if (hover_item != HIT_NONE && item_rect(hover_item, visible, &hx, &hy, &hw, &hh)) {
        if (g_hover_a.x < 0.03) {                       // was invisible: appear in place
            liquid_snap(&g_hover_pill, hx, hx + hw);
            spring_snap(&g_hover_y0, hy);
            spring_snap(&g_hover_y1, hy + hh);
        }
        liquid_target(&g_hover_pill, hx, hx + hw);
        g_hover_y0.t = hy;
        g_hover_y1.t = hy + hh;
        g_hover_a.t = 1.0;
    } else {
        g_hover_a.t = 0.0;
    }

    // focused task pill
    int ai = -1;
    for (int i = 0; i < visible; i++)
        if (group_has_window(&groups[i], active)) { ai = i; break; }
    if (ai >= 0) {
        double L = task_x(ai), R = L + TASK_W;
        if (g_active_a.x < 0.03) liquid_snap(&g_active_pill, L, R);
        liquid_target(&g_active_pill, L, R);
        g_active_a.t = 1.0;
    } else {
        g_active_a.t = 0.0;
    }

    // per-task magnification, lift and indicator
    int hi = (hover_item >= 0 && hover_item < visible) ? hover_item : -1;
    for (int i = 0; i < MAX_GROUPS; i++) {
        int d = (hi < 0) ? 99 : abs(i - hi);
        double f = (d == 0) ? 1.0 : (d == 1) ? 0.30 : (d == 2) ? 0.08 : 0.0;
        g_task_scale[i].t = 1.0 + 0.14 * f;
        g_task_lift[i].t  = (d == 0) ? 2.0 : (d == 1) ? 0.6 : 0.0;
        int is_act = (i < visible) && group_has_window(&groups[i], active);
        g_task_ind[i].t = is_act ? 16.0 : 4.0;
    }
    g_launch_scale.t = (hover_item == HIT_LAUNCHER) ? 1.12 : 1.0;

    double lw = left_width(visible);
    if (g_left_w.x < 1) spring_snap(&g_left_w, lw);
    g_left_w.t = lw;

    // workspace blob
    int total = desktop_count();
    int max_first = total - PAGER_TILES;
    if (max_first < 0) max_first = 0;
    if (pager_first > max_first) pager_first = max_first;
    if (pager_first < 0) pager_first = 0;
    int slot = current_desktop() - pager_first;
    double L = pager_x(g_dock_w) + slot * PAGER_TILE_W + 2;
    liquid_target(&g_pager_pill, L, L + PAGER_TILE_W - 4);
}

// One physics step for everything on the panel. Returns 1 while anything still moves.
static int anim_step(double dt) {
    int busy = 0;
    busy |= liquid_run(&g_active_pill, dt);
    busy |= spring_run(&g_left_w, 320, 0.72, dt, 0.1);
    busy |= liquid_run(&g_pager_pill, dt);
    busy |= liquid_run(&g_hover_pill, dt);
    busy |= spring_run(&g_hover_y0, 520, 0.85, dt, 0.05);
    busy |= spring_run(&g_hover_y1, 520, 0.85, dt, 0.05);
    busy |= spring_run(&g_hover_a, 380, 1.0, dt, 0.004);
    busy |= spring_run(&g_active_a, 300, 1.0, dt, 0.004);
    busy |= spring_run(&g_launch_scale, 420, 0.55, dt, 0.002);
    for (int i = 0; i < MAX_GROUPS; i++) {
        busy |= spring_run(&g_task_scale[i], 420, 0.55, dt, 0.002);
        busy |= spring_run(&g_task_lift[i], 380, 0.70, dt, 0.05);
        busy |= spring_run(&g_task_jelly[i], 500, 0.28, dt, 0.002);
        busy |= spring_run(&g_task_ind[i], 360, 0.80, dt, 0.05);
    }
    return busy;
}

/* ------------------------------------------------------------------ */
/*  Painting                                                           */
/* ------------------------------------------------------------------ */

// Pill path whose height squeezes a little while it is stretched (water-drop feel)
static void liquid_path(cairo_t *cr, const Liquid *p, double y, double h, double rest_w) {
    double w = p->r.x - p->l.x;
    double s = (w - rest_w) / (rest_w > 1.0 ? rest_w : 1.0);
    if (s < 0) s = 0;
    if (s > 1.5) s = 1.5;
    double hh = h * (1.0 - 0.14 * s);
    rounded_rect_path(cr, p->l.x, y + (h - hh) / 2.0, w, hh, hh / 2.0);
}

static double left_width(int n) {
    double w = EDGE_PAD + LAUNCHER_W + EDGE_PAD;
    if (n > 0) w += SECTION_GAP + n * (TASK_W + TASK_GAP) - TASK_GAP;
    return w;
}

static double right_x(int w) { return pager_x(w) - EDGE_PAD; }

static int in_islands(int x, int y, int w) {
    if (y < 0 || y >= PANEL_HEIGHT) return 0;
    return x < g_left_w.x || x >= right_x(w) ||
           (x >= clock_x(w) && x < clock_x(w) + CLOCK_W);
}

// Sirf islands click pakrein, khali jagah se click neeche wali window tak jaye
static void update_input_shape(int w) {
    static int last_l = -1, last_r = -1;
    int l = (int)ceil(g_left_w.x), r = (int)right_x(w);
    if (l == last_l && r == last_r) return;
    last_l = l; last_r = r;
    XRectangle rc[3] = {
        { 0, 0, l, PANEL_HEIGHT },
        { clock_x(w), 0, CLOCK_W, PANEL_HEIGHT },
        { r, 0, w - r, PANEL_HEIGHT }
    };
    XShapeCombineRectangles(g_display, dock_win, ShapeInput, 0, 0, rc, 3, ShapeSet, Unsorted);
}

static cairo_pattern_t *accent_gradient(double x0, double x1, double a) {
    cairo_pattern_t *p = cairo_pattern_create_linear(x0, 0, x1, 0);
    cairo_pattern_add_color_stop_rgba(p, 0.0, 0.54, 0.71, 0.98, a);   // neela
    cairo_pattern_add_color_stop_rgba(p, 0.5, 0.78, 0.75, 1.00, a);   // lavender
    cairo_pattern_add_color_stop_rgba(p, 1.0, 1.00, 0.69, 0.78, a);   // pink
    return p;
}

static void fill_island(cairo_t *cr) {
    cairo_path_t *path = cairo_copy_path(cr);

    // 1) naram drop shadow island ke neeche
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_rectangle(cr, 0, 0, g_dock_w, WIN_H);
    cairo_clip(cr);
    cairo_translate(cr, 0, 2.0);
    cairo_append_path(cr, path);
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
    cairo_append_path(cr, path);
    cairo_pattern_t *bg = cairo_pattern_create_linear(0, 0, 0, PANEL_HEIGHT);
    cairo_pattern_add_color_stop_rgba(bg, 0.0, 0.055, 0.055, 0.075, PANEL_ALPHA);
    cairo_pattern_add_color_stop_rgba(bg, 1.0, 0.118, 0.110, 0.160, PANEL_ALPHA);
    cairo_set_source(cr, bg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(bg);

    // 3) andar ka rangeen wash + inner rim light (island ke shape ke andar clip)
    cairo_save(cr);
    cairo_clip_preserve(cr);

    cairo_pattern_t *w1 = cairo_pattern_create_radial(0, 0, 0, 0, 0, g_dock_w * 0.55);
    cairo_pattern_add_color_stop_rgba(w1, 0.0, 0.54, 0.71, 0.98, 0.16);
    cairo_pattern_add_color_stop_rgba(w1, 1.0, 0.54, 0.71, 0.98, 0.0);
    cairo_set_source(cr, w1);
    cairo_paint(cr);
    cairo_pattern_destroy(w1);

    cairo_pattern_t *w2 = cairo_pattern_create_radial(g_dock_w, 0, 0, g_dock_w, 0, g_dock_w * 0.55);
    cairo_pattern_add_color_stop_rgba(w2, 0.0, 1.0, 0.69, 0.78, 0.14);
    cairo_pattern_add_color_stop_rgba(w2, 1.0, 1.0, 0.69, 0.78, 0.0);
    cairo_set_source(cr, w2);
    cairo_paint(cr);
    cairo_pattern_destroy(w2);

    cairo_pattern_t *gl = cairo_pattern_create_linear(0, 0, 0, PANEL_HEIGHT);   // glossy upar ka hissa
    cairo_pattern_add_color_stop_rgba(gl, 0.0, 1, 1, 1, 0.07);
    cairo_pattern_add_color_stop_rgba(gl, 0.55, 1, 1, 1, 0.0);
    cairo_set_source(cr, gl);
    cairo_paint(cr);
    cairo_pattern_destroy(gl);

    cairo_append_path(cr, path);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.10);   // 1px andar ki roshni
    cairo_set_line_width(cr, 3.0);
    cairo_stroke(cr);
    cairo_restore(cr);

    // 4) aurora glow: naram halo, phir tez accent line
    cairo_save(cr);
    cairo_new_path(cr);                       // screen ke kinaron par line na aaye
    cairo_rectangle(cr, 1.5, 1.5, g_dock_w - 3, WIN_H);
    cairo_clip(cr);
    cairo_append_path(cr, path);

    const double width[5] = { 13.0, 8.0, 5.0, 3.0, 1.4 };
    const double alpha[5] = { 0.025, 0.045, 0.08, 0.14, 0.90 };
    for (int i = 0; i < 5; i++) {
        cairo_pattern_t *g = accent_gradient(0, g_dock_w, alpha[i]);
        cairo_set_source(cr, g);
        cairo_set_line_width(cr, width[i]);
        cairo_stroke_preserve(cr);
        cairo_pattern_destroy(g);
    }
    cairo_restore(cr);
    cairo_path_destroy(path);
    cairo_new_path(cr);
}

// Teen islands jo screen ke top se "beh kar" latakte hain
static void draw_panel_background(cairo_t *cr, int w) {
    double H = PANEL_HEIGHT, s = CORNER, r = PANEL_RADIUS;

    // left
    double x1 = g_left_w.x;
    cairo_new_path(cr);
    cairo_move_to(cr, 0, 0);
    cairo_line_to(cr, 0, H + s);
    cairo_arc(cr, s, H + s, s, M_PI, 1.5 * M_PI);
    cairo_arc_negative(cr, x1 - r, H - r, r, M_PI / 2, 0);
    cairo_arc(cr, x1 + s, s, s, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
    fill_island(cr);

    // center
    double c0 = clock_x(w), c1 = c0 + CLOCK_W;
    cairo_arc(cr, c0 - s, s, s, 1.5 * M_PI, 2 * M_PI);
    cairo_arc_negative(cr, c0 + r, H - r, r, M_PI, M_PI / 2);
    cairo_arc_negative(cr, c1 - r, H - r, r, M_PI / 2, 0);
    cairo_arc(cr, c1 + s, s, s, M_PI, 1.5 * M_PI);
    cairo_close_path(cr);
    fill_island(cr);

    // right
    double x0 = right_x(w);
    cairo_arc(cr, x0 - s, s, s, 1.5 * M_PI, 2 * M_PI);
    cairo_arc_negative(cr, x0 + r, H - r, r, M_PI, M_PI / 2);
    cairo_arc(cr, w - s, H + s, s, 1.5 * M_PI, 2 * M_PI);
    cairo_line_to(cr, w, 0);
    cairo_close_path(cr);
    fill_island(cr);
}

// Rounded container pill (pager / clock)
static void draw_container(cairo_t *cr, double x, double y, double w, double h) {
    rounded_rect_path(cr, x, y, w, h, h / 2.0);
    cairo_pattern_t *cg = cairo_pattern_create_linear(0, y, 0, y + h);
    cairo_pattern_add_color_stop_rgba(cg, 0.0, 0.14, 0.13, 0.19, 0.80);
    cairo_pattern_add_color_stop_rgba(cg, 1.0, 0.08, 0.08, 0.11, 0.70);
    cairo_set_source(cr, cg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(cg);
    cairo_pattern_t *cr_rim = cairo_pattern_create_linear(0, y, 0, y + h);
    cairo_pattern_add_color_stop_rgba(cr_rim, 0.0, 1, 1, 1, 0.16);
    cairo_pattern_add_color_stop_rgba(cr_rim, 1.0, 1, 1, 1, 0.04);
    cairo_set_source(cr, cr_rim);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    cairo_pattern_destroy(cr_rim);
}

static void draw_active_pill(cairo_t *cr) {
    double a = g_active_a.x;
    if (a < 0.01) return;
    liquid_path(cr, &g_active_pill, BTN_Y, TASK_H, TASK_W);
    SET_ACCENT(cr, 0.07 * a);                      // glow
    cairo_set_line_width(cr, 9.0);
    cairo_stroke_preserve(cr);
    SET_ACCENT(cr, 0.12 * a);
    cairo_set_line_width(cr, 5.0);
    cairo_stroke_preserve(cr);
    cairo_pattern_t *g = cairo_pattern_create_linear(0, BTN_Y, 0, BTN_Y + TASK_H);
    cairo_pattern_add_color_stop_rgba(g, 0.0, 0.500, 0.400, 0.850, 0.96 * a);
    cairo_pattern_add_color_stop_rgba(g, 1.0, 0.700, 0.330, 0.570, 0.96 * a);
    cairo_set_source(cr, g);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(g);
    cairo_pattern_t *gs = cairo_pattern_create_linear(0, BTN_Y, 0, BTN_Y + TASK_H);   // glossy shine
    cairo_pattern_add_color_stop_rgba(gs, 0.0, 1, 1, 1, 0.26 * a);
    cairo_pattern_add_color_stop_rgba(gs, 0.5, 1, 1, 1, 0.0);
    cairo_set_source(cr, gs);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(gs);
    SET_ACCENT(cr, 0.55 * a);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
}

static void draw_hover_pill(cairo_t *cr) {
    double a = g_hover_a.x;
    if (a < 0.01) return;
    double y = g_hover_y0.x, h = g_hover_y1.x - g_hover_y0.x;
    if (h < 4) return;
    liquid_path(cr, &g_hover_pill, y, h, g_hover_pill.r.t - g_hover_pill.l.t);
    cairo_pattern_t *hg = cairo_pattern_create_linear(0, y, 0, y + h);
    cairo_pattern_add_color_stop_rgba(hg, 0.0, 1, 1, 1, 0.16 * a);
    cairo_pattern_add_color_stop_rgba(hg, 1.0, 1, 1, 1, 0.05 * a);
    cairo_set_source(cr, hg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(hg);
    SET_ACCENT(cr, 0.32 * a);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
}

// Application launcher button (left side, like Kickoff)
static void draw_launcher(cairo_t *cr) {
    if (!g_launcher_icon_resolved) {          // resolve once (reset when the icon theme changes)
        g_launcher_icon_path = get_rofi_icon_path();
        g_launcher_icon_resolved = 1;
    }
    const char *icon_path = g_launcher_icon_path;

    double bx = EDGE_PAD, by = BTN_Y;
    double sz = ICON_SIZE;
    double ix = bx + (LAUNCHER_W - sz) / 2.0;
    double iy = by + (TASK_H - sz) / 2.0;
    double sc = g_launch_scale.x;

    cairo_new_path(cr);
    cairo_arc(cr, bx + LAUNCHER_W / 2.0, by + TASK_H / 2.0, TASK_H / 2.0 - 1, 0, 2 * M_PI);
    cairo_pattern_t *ld = cairo_pattern_create_linear(0, by, 0, by + TASK_H);
    cairo_pattern_add_color_stop_rgba(ld, 0.0, 0.78, 0.75, 1.0, 0.26);
    cairo_pattern_add_color_stop_rgba(ld, 1.0, 1.0, 0.69, 0.78, 0.10);
    cairo_set_source(cr, ld);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(ld);
    cairo_pattern_t *lr = accent_gradient(bx, bx + LAUNCHER_W, 0.60);
    cairo_set_source(cr, lr);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    cairo_pattern_destroy(lr);

    cairo_save(cr);
    cairo_translate(cr, ix + sz / 2.0, iy + sz / 2.0);
    cairo_scale(cr, sc, sc);
    cairo_translate(cr, -(ix + sz / 2.0), -(iy + sz / 2.0));

    int drawn = 0;
    if (icon_path && g_str_has_suffix(icon_path, ".svg") && strstr(icon_path, "symbolic")) {
        // symbolic icons are monochrome: recolour them to the panel text colour
        IconEntry *ent = icon_cache_get(icon_path);      // parsed once, not on every frame
        RsvgHandle *handle = ent ? ent->svg : NULL;
        if (handle) {
            cairo_surface_t *rec_surf = cairo_recording_surface_create(CAIRO_CONTENT_COLOR_ALPHA, NULL);
            cairo_t *rec_cr = cairo_create(rec_surf);
            RsvgRectangle viewport = { .x = 0, .y = 0, .width = sz, .height = sz };
            rsvg_handle_render_document(handle, rec_cr, &viewport, NULL);
            cairo_destroy(rec_cr);

            cairo_save(cr);
            SET_ACCENT(cr, 0.95);
            cairo_mask_surface(cr, rec_surf, ix, iy);
            cairo_restore(cr);

            cairo_surface_destroy(rec_surf);
            drawn = 1;
        }
    } else if (icon_path) {
        draw_icon(cr, icon_path, ix, iy, sz, sz);   // regular themed icon: as the theme designed it
        drawn = 1;
    }
    if (!drawn) draw_app_grid_icon(cr, ix, iy, sz, 0.816, 0.737, 1.0, 0.95);

    cairo_restore(cr);
}

// One icon-only task button
static void draw_task(cairo_t *cr, int i, AppGroup *g, int is_active, int is_hovered) {
    (void)is_hovered;
    double bx = task_x(i), by = BTN_Y;
    double sc = g_task_scale[i].x, jl = g_task_jelly[i].x, lift = g_task_lift[i].x;

    double ix = bx + (TASK_W - ICON_SIZE) / 2.0;
    double iy = by + (TASK_H - ICON_SIZE) / 2.0 + lift;
    double pivx = ix + ICON_SIZE / 2.0;
    double pivy = iy + ICON_SIZE * 0.75;               // squash against the "floor"
    double sx = sc * (1.0 + jl);
    double sy = sc * (1.0 - (jl > 0 ? 0.6 : 0.35) * jl);

    cairo_save(cr);
    cairo_translate(cr, pivx, pivy);
    cairo_scale(cr, sx, sy);
    cairo_translate(cr, -pivx, -pivy);

    if (g->icon_path && file_exists(g->icon_path)) {
        draw_icon(cr, g->icon_path, ix, iy, ICON_SIZE, ICON_SIZE);
    } else {
        // Fallback: tonal tile with the first letter
        rounded_rect_path(cr, ix + 1, iy + 1, ICON_SIZE - 2, ICON_SIZE - 2, (ICON_SIZE - 2) / 2.0);
        cairo_pattern_t *fb = cairo_pattern_create_linear(ix, iy, ix, iy + ICON_SIZE);
        cairo_pattern_add_color_stop_rgb(fb, 0.0, 0.816, 0.737, 1.0);
        cairo_pattern_add_color_stop_rgb(fb, 1.0, 0.580, 0.470, 0.870);
        cairo_set_source(cr, fb);
        cairo_fill(cr);
        cairo_pattern_destroy(fb);

        if (g->class_name && g->class_name[0]) {
            char letter[2] = { (char)toupper((unsigned char)g->class_name[0]), '\0' };
            set_font(cr, 14, 1);
            cairo_text_extents_t ext;
            cairo_text_extents(cr, letter, &ext);
            SET_HEX(cr, M3_ON_PRIMARY, 1.0);
            cairo_move_to(cr, ix + ICON_SIZE / 2.0 - ext.width / 2.0 - ext.x_bearing,
                              iy + ICON_SIZE / 2.0 - ext.height / 2.0 - ext.y_bearing);
            cairo_show_text(cr, letter);
        }
    }
    cairo_restore(cr);

    // Running indicator: a dot that stretches into a pill (and turns lavender) when focused
    double ind_w = g_task_ind[i].x;
    double ind_h = 3.0;
    double ind_x = bx + (TASK_W - ind_w) / 2.0;
    double ind_y = by + TASK_H - 2.5;
    if (is_active && ind_w > 6.0) {
        rounded_rect_path(cr, ind_x - 3, ind_y - 2, ind_w + 6, ind_h + 4, (ind_h + 4) / 2.0);
        SET_ACCENT(cr, 0.22);
        cairo_fill(cr);
    }
    rounded_rect_path(cr, ind_x, ind_y, ind_w, ind_h, ind_h / 2.0);
    if (is_active) {
        cairo_pattern_t *ig = accent_gradient(ind_x, ind_x + ind_w + 0.01, 1.0);
        cairo_set_source(cr, ig);
        cairo_pattern_destroy(ig);
    } else {
        set_mix(cr, M3_ON_SURF_VAR, M3_PRIMARY, (ind_w - 4.0) / 12.0, 0.65);
    }
    cairo_fill(cr);

    // Window-count badge
    if (g->window_count > 1) {
        double r = 6.5;
        double cx = pivx + (ICON_SIZE / 2.0 - 1) * sc;
        double cy = pivy - (pivy - iy - 4) * sc;

        cairo_arc(cr, cx, cy, r + 1.4, 0, 2 * M_PI);       // ring in panel colour
        SET_HEX(cr, M3_SURFACE, 1.0);
        cairo_fill(cr);

        cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
        cairo_pattern_t *bgp = accent_gradient(cx - r, cx + r, 1.0);
        cairo_set_source(cr, bgp);
        cairo_fill(cr);
        cairo_pattern_destroy(bgp);

        char count_str[8];
        snprintf(count_str, sizeof(count_str), "%d", g->window_count);
        set_font(cr, 9, 1);
        cairo_text_extents_t ext;
        cairo_text_extents(cr, count_str, &ext);
        SET_HEX(cr, M3_ON_PRIMARY, 1.0);
        cairo_move_to(cr, cx - ext.width / 2.0 - ext.x_bearing, cy - ext.height / 2.0 - ext.y_bearing);
        cairo_show_text(cr, count_str);
    }
}

static void draw_ccmenu_button(cairo_t *cr, int w, int hovered) {
    double bx = ccmenu_x(w), by = BTN_Y;

    rounded_rect_path(cr, bx + 0.5, by + 0.5, CCMENU_W - 1, TASK_H - 1, TASK_H / 2.0);
    cairo_pattern_t *cf = cairo_pattern_create_linear(bx, by, bx + CCMENU_W, by + TASK_H);
    cairo_pattern_add_color_stop_rgba(cf, 0.0, 0.54, 0.71, 0.98, hovered ? 0.34 : 0.18);
    cairo_pattern_add_color_stop_rgba(cf, 1.0, 1.00, 0.69, 0.78, hovered ? 0.30 : 0.14);
    cairo_set_source(cr, cf);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(cf);
    cairo_pattern_t *cb = accent_gradient(bx, bx + CCMENU_W, hovered ? 0.85 : 0.50);
    cairo_set_source(cr, cb);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    cairo_pattern_destroy(cb);

    double cx = bx + CCMENU_W / 2.0;
    double cy = by + TASK_H / 2.0;
    double half = 8.5;
    double knob_x[2] = { cx + 3.5, cx - 3.5 };
    double row_y[2]  = { cy - 4.5, cy + 4.5 };

    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 2.0);
    for (int r = 0; r < 2; r++) {
        SET_HEX(cr, M3_ON_SURF_VAR, hovered ? 0.85 : 0.60);
        cairo_move_to(cr, cx - half, row_y[r]);
        cairo_line_to(cr, cx + half, row_y[r]);
        cairo_stroke(cr);

        cairo_arc(cr, knob_x[r], row_y[r], 3.2, 0, 2 * M_PI);
        SET_ACCENT(cr, 1.0);
        cairo_fill(cr);
    }
}

// Digital clock (time over date) in a soft container pill
static void draw_clock(cairo_t *cr, int w) {
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);

    char tbuf[24], dbuf[32];
    strftime(tbuf, sizeof(tbuf), CLOCK_FORMAT, &tmv);
    strftime(dbuf, sizeof(dbuf), "%a %d %b", &tmv);

    cairo_text_extents_t te, de;
    set_font(cr, 14, 1);
    cairo_text_extents(cr, tbuf, &te);
    set_font(cr, 11.5, 0);
    cairo_text_extents(cr, dbuf, &de);

    double x = clock_x(w) + (CLOCK_W - (te.x_advance + 20 + de.x_advance)) / 2.0;
    double base = PANEL_HEIGHT / 2.0 + 5;

    set_font(cr, 14, 1);
    cairo_pattern_t *tg = accent_gradient(x, x + te.x_advance, 1.0);
    cairo_set_source(cr, tg);
    cairo_move_to(cr, x, base);
    cairo_show_text(cr, tbuf);
    cairo_pattern_destroy(tg);

    cairo_new_path(cr);
    cairo_arc(cr, x + te.x_advance + 10, PANEL_HEIGHT / 2.0, 2.5, 0, 2 * M_PI);
    SET_HEX(cr, M3_TERTIARY, 1.0);
    cairo_fill(cr);

    set_font(cr, 11.5, 0);
    SET_HEX(cr, M3_ON_SURF_VAR, 0.9);
    cairo_move_to(cr, x + te.x_advance + 20, base - 0.5);
    cairo_show_text(cr, dbuf);
}

// Workspace pager: container pill + a liquid lavender blob that slides to the active desktop
static void draw_workspace_pager(cairo_t *cr, int hovered_item) {
    (void)hovered_item;
    int total = desktop_count();
    if (total < 1) total = 1;
    int visible = total - pager_first;
    if (visible > PAGER_TILES) visible = PAGER_TILES;
    int active = current_desktop();
    if (active < 0) active = 0;
    int px = pager_x(g_dock_w);

    double cx0 = px - 1, cw = visible * PAGER_TILE_W + 2;
    draw_container(cr, cx0, BTN_Y + 4, cw, TASK_H - 8);

    // blob (clipped to the container so it can slide in/out when the pager scrolls)
    cairo_save(cr);
    rounded_rect_path(cr, cx0, BTN_Y + 4, cw, TASK_H - 8, (TASK_H - 8) / 2.0);
    cairo_clip(cr);
    liquid_path(cr, &g_pager_pill, BTN_Y + 7, TASK_H - 14, PAGER_TILE_W - 4);
    cairo_pattern_t *pg = cairo_pattern_create_linear(g_pager_pill.l.x, 0, g_pager_pill.r.x, 0);
    cairo_pattern_add_color_stop_rgb(pg, 0.0, 0.776, 0.749, 1.0);
    cairo_pattern_add_color_stop_rgb(pg, 1.0, 1.0, 0.694, 0.784);
    cairo_set_source(cr, pg);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(pg);
    cairo_pattern_t *pgl = cairo_pattern_create_linear(0, BTN_Y + 7, 0, BTN_Y + TASK_H - 7);
    cairo_pattern_add_color_stop_rgba(pgl, 0.0, 1, 1, 1, 0.35);
    cairo_pattern_add_color_stop_rgba(pgl, 0.6, 1, 1, 1, 0.0);
    cairo_set_source(cr, pgl);
    cairo_fill(cr);
    cairo_pattern_destroy(pgl);
    cairo_restore(cr);

    double bl = g_pager_pill.l.x, br = g_pager_pill.r.x;
    for (int slot = 0; slot < visible; slot++) {
        int desktop = pager_first + slot;
        double x = px + slot * PAGER_TILE_W + 2;
        double y = BTN_Y + 7;
        double w = PAGER_TILE_W - 4;
        double h = TASK_H - 14;

        double ov = fmin(br, x + w) - fmax(bl, x);
        double cov = ov / w;
        if (cov < 0) cov = 0;
        if (cov > 1) cov = 1;

        if (desktop != active) {                 // baaki workspaces sirf dots
            if (cov < 0.5) {
                cairo_new_path(cr);
                cairo_arc(cr, x + w / 2.0, y + h / 2.0, 3.0, 0, 2 * M_PI);
                SET_HEX(cr, M3_ON_SURF_VAR, 0.45);
                cairo_fill(cr);
            }
            continue;
        }

        char label[8];
        snprintf(label, sizeof(label), "%d", desktop + 1);
        set_font(cr, 11, desktop == active);
        cairo_text_extents_t ext;
        cairo_text_extents(cr, label, &ext);
        set_mix(cr, M3_ON_SURF_VAR, M3_ON_PRIMARY, cov, 0.55 + 0.45 * cov);   // text flips colour as the blob passes
        cairo_move_to(cr, x + (w - ext.width) / 2.0 - ext.x_bearing,
                      y + (h - ext.height) / 2.0 - ext.y_bearing);
        cairo_show_text(cr, label);
    }
}

// Snapshot of the window list. Every X round trip can block when the compositor is busy, and
// redraw_dock() used to re-query every window on EVERY animation frame (60x a second).
// Event-driven redraws still refresh it; animation frames reuse it for up to 250 ms.
static AppGroup *g_snap_groups = NULL;
static int       g_snap_count = 0;
static Window    g_snap_active = None;
static gint64    g_snap_time = 0;
static int       g_anim_frame = 0;      // set by the animation tick only
static int       g_last_group_count = 0; // for cheap hit-testing on mouse motion

void redraw_dock(void) {
    gint64 now_us = g_get_monotonic_time();
    if (!(g_anim_frame && g_snap_time && now_us - g_snap_time < 250000)) {
        free_groups(g_snap_groups, g_snap_count);
        g_snap_groups = get_grouped_apps(g_display, &g_snap_count);
        g_snap_active = get_active_window(g_display);
        g_snap_time = now_us;
    }
    AppGroup *groups = g_snap_groups;
    int group_count = g_snap_count;
    Window active = g_snap_active;
    g_last_group_count = group_count;

    if (!dock_surface) {
        dock_surface = cairo_xlib_surface_create(g_display, dock_win, g_vinfo.visual,
                                                 g_dock_w, WIN_H);
        dock_cr = cairo_create(dock_surface);
    }

    int task_limit_x = task_limit(g_dock_w);
    int max_visible_tasks = (task_limit_x > TASKS_X)
        ? (task_limit_x - TASKS_X + TASK_GAP) / (TASK_W + TASK_GAP) : 0;
    if (max_visible_tasks > group_count) max_visible_tasks = group_count;
    update_anim_targets(groups, max_visible_tasks, active);

    cairo_surface_t *buffer = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, g_dock_w, WIN_H);
    cairo_t *bcr = cairo_create(buffer);

    cairo_set_operator(bcr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(bcr);
    cairo_set_operator(bcr, CAIRO_OPERATOR_OVER);

    draw_panel_background(bcr, g_dock_w);
    update_input_shape(g_dock_w);

    // liquid pills first, content on top
    draw_active_pill(bcr);
    draw_hover_pill(bcr);

    draw_launcher(bcr);
    for (int i = 0; i < max_visible_tasks; i++) {
        draw_task(bcr, i, &groups[i], group_has_window(&groups[i], active), hover_item == i);
    }

    draw_workspace_pager(bcr, hover_item);
    draw_clock(bcr, g_dock_w);
    draw_ccmenu_button(bcr, g_dock_w, hover_item == HIT_CCMENU);

    cairo_surface_flush(buffer);

    cairo_set_operator(dock_cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(dock_cr, buffer, 0, 0);
    cairo_paint(dock_cr);
    cairo_surface_flush(dock_surface);

    cairo_destroy(bcr);
    cairo_surface_destroy(buffer);
}

int main() {
    Display *display = XOpenDisplay(NULL);
    if (!display) {
        fprintf(stderr, "Cannot open X display\n");
        return 1;
    }
    XSetErrorHandler(x_error_handler);
    g_display = display;
    anim_init();

    build_desktop_cache();

    int screen = DefaultScreen(display);
    g_screen = screen;
    g_screen_width = DisplayWidth(display, screen);
    g_screen_height = DisplayHeight(display, screen);

    Window root = RootWindow(display, screen);

    if (!XMatchVisualInfo(display, screen, 32, TrueColor, &g_vinfo)) {
        fprintf(stderr, "my_dock: no 32-bit TrueColor visual available\n");
        return 1;
    }

    XSetWindowAttributes wattrs;
    wattrs.override_redirect = False;
    wattrs.background_pixel = 0;
    wattrs.border_pixel = 0;
    wattrs.colormap = XCreateColormap(display, root, g_vinfo.visual, AllocNone);

    // Full-width panel pinned to the top edge
    g_dock_w = g_screen_width - 2 * PANEL_MARGIN;
    g_dock_x = PANEL_MARGIN;
    g_dock_y = 0;

    Window win = XCreateWindow(
        display, root,
        g_dock_x, g_dock_y, g_dock_w, WIN_H, 0,
        g_vinfo.depth, InputOutput, g_vinfo.visual,
        CWOverrideRedirect | CWBackPixel | CWBorderPixel | CWColormap, &wattrs
    );
    dock_win = win;

    Atom net_client_list = XInternAtom(display, "_NET_CLIENT_LIST", False);
    Atom net_active_win  = XInternAtom(display, "_NET_ACTIVE_WINDOW", False);
    net_current_desktop_atom = XInternAtom(display, "_NET_CURRENT_DESKTOP", False);
    net_number_desktops_atom = XInternAtom(display, "_NET_NUMBER_OF_DESKTOPS", False);
    XSelectInput(display, root, PropertyChangeMask);

    Atom wm_type = XInternAtom(display, "_NET_WM_WINDOW_TYPE", False);
    Atom wm_dock = XInternAtom(display, "_NET_WM_WINDOW_TYPE_DOCK", False);
    XChangeProperty(display, win, wm_type, XA_ATOM, 32, PropModeReplace, (unsigned char *)&wm_dock, 1);

    Atom net_wm_state = XInternAtom(display, "_NET_WM_STATE", False);
    Atom state_atoms[2];
    state_atoms[0] = XInternAtom(display, "_NET_WM_STATE_ABOVE", False);
    state_atoms[1] = XInternAtom(display, "_NET_WM_STATE_STICKY", False);
    XChangeProperty(display, win, net_wm_state, XA_ATOM, 32, PropModeReplace, (unsigned char *)state_atoms, 2);

    // Reserve screen space (panel width is fixed now, so this is set once)
    unsigned long top = PANEL_HEIGHT - GAP_TRIM;
    unsigned long strut[4] = {0, 0, top, 0};
    XChangeProperty(display, win, XInternAtom(display, "_NET_WM_STRUT", False),
                    XA_CARDINAL, 32, PropModeReplace, (unsigned char *)strut, 4);
    unsigned long strut_partial[12] = {0, 0, top, 0, 0, 0, 0, 0,
                                       0, (unsigned long)(g_screen_width - 1), 0, 0};
    XChangeProperty(display, win, XInternAtom(display, "_NET_WM_STRUT_PARTIAL", False),
                    XA_CARDINAL, 32, PropModeReplace, (unsigned char *)strut_partial, 12);

    XSelectInput(display, win, ExposureMask | ButtonPressMask | KeyPressMask | PointerMotionMask | LeaveWindowMask);
    XMapWindow(display, win);

    redraw_dock();

    int last_minute = -1;
    int theme_poll_tick = 0;
    struct timespec ts_prev;
    clock_gettime(CLOCK_MONOTONIC, &ts_prev);
    int prev_busy = 0;
    int slept_idle = 0;
    gint64 last_theme_poll = g_get_monotonic_time();
    XEvent ev;
    while (1) {
        while (XPending(display)) {
            XNextEvent(display, &ev);

            if (ev.type == Expose) {
                if (ev.xexpose.count == 0) {
                    if (ev.xexpose.window == popup_win) popup_render();
                    else redraw_dock();
                }

            } else if (ev.type == PropertyNotify &&
                       (ev.xproperty.atom == net_client_list || ev.xproperty.atom == net_active_win || ev.xproperty.atom == net_current_desktop_atom || ev.xproperty.atom == net_number_desktops_atom)) {
                // coalesce bursts of window-list / focus changes into one redraw
                XEvent peek;
                while (XPending(display)) {
                    XPeekEvent(display, &peek);
                    if (peek.type == PropertyNotify &&
                        (peek.xproperty.atom == net_client_list || peek.xproperty.atom == net_active_win || peek.xproperty.atom == net_current_desktop_atom || peek.xproperty.atom == net_number_desktops_atom)) {
                        XNextEvent(display, &peek);
                    } else {
                        break;
                    }
                }
                redraw_dock();

            } else if (ev.type == MotionNotify && ev.xmotion.window == win) {
                // Hit-test against the last drawn layout: no X round trips per mouse event.
                int item = hit_test(ev.xmotion.x, ev.xmotion.y, g_last_group_count);
                int changed = 0;

                if (item != hover_item) {
                    hover_item = item;
                    changed = 1;
                }

                int show_ok = 0;
                if (item >= 0) {
                    if (hovered_group_idx != item) {
                        // only now (hover moved to another app) do we need the window list
                        int group_count = 0;
                        AppGroup *groups = get_grouped_apps(display, &group_count);
                        if (groups && item < group_count) {
                            hovered_group_idx = item;
                            show_popup(display, screen, g_dock_x + task_x(item) + TASK_W / 2, g_dock_y + PANEL_HEIGHT, &groups[item]);
                            changed = 1;
                            show_ok = 1;
                        }
                        free_groups(groups, group_count);
                    } else {
                        show_ok = 1;
                    }
                }
                if (!show_ok && hovered_group_idx != -1) {
                    hide_popup(display);
                    changed = 1;
                }

                if (changed) redraw_dock();

            } else if (ev.type == MotionNotify && popup_win != None && ev.xmotion.window == popup_win) {
                popup_set_hover_row(popup_row_at(ev.xmotion.y));

            } else if (ev.type == LeaveNotify && (ev.xcrossing.window == win || ev.xcrossing.window == popup_win)) {
                if (ev.xcrossing.window == popup_win) popup_set_hover_row(-1);
                Window root_ret, child_ret;
                int root_x, root_y, win_x, win_y;
                unsigned int mask;
                XQueryPointer(display, root, &root_ret, &child_ret,
                              &root_x, &root_y, &win_x, &win_y, &mask);

                int over_dock = in_islands(root_x - g_dock_x, root_y - g_dock_y, g_dock_w);

                if (!over_dock && !point_in_popup(root_x, root_y)) {
                    hide_popup(display);
                    hover_item = HIT_NONE;
                    redraw_dock();
                }

            } else if (ev.type == ButtonPress) {
                // Click inside the window-list popup
                if (ev.xbutton.window == popup_win) {
                    int clicked_idx = popup_row_at(ev.xbutton.y);

                    int group_count = 0;
                    AppGroup *groups = get_grouped_apps(display, &group_count);

                    if (groups && hovered_group_idx >= 0 && hovered_group_idx < group_count &&
                        clicked_idx >= 0 && clicked_idx < groups[hovered_group_idx].window_count) {
                        activate_window(display, groups[hovered_group_idx].windows[clicked_idx]);
                    }
                    free_groups(groups, group_count);

                    hide_popup(display);
                    redraw_dock();
                    continue;
                }

                if (ev.xbutton.window != win) continue;

                // Mouse wheel scrolls the pager without changing button sizes.
                // if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                //     ev.xbutton.x >= pager_x(g_dock_w) &&
                //     ev.xbutton.x < pager_x(g_dock_w) + PAGER_W) {
                //     int total = desktop_count();
                //     int max_first = total - PAGER_TILES;
                //     if (max_first < 0) max_first = 0;
                //     pager_first += (ev.xbutton.button == Button4) ? -1 : 1;
                //     if (pager_first < 0) pager_first = 0;
                //     if (pager_first > max_first) pager_first = max_first;
                //     redraw_dock();
                //     continue;
                // }
                // Mouse wheel scrolls the pager without changing button sizes.
                if ((ev.xbutton.button == Button4 || ev.xbutton.button == Button5) &&
                    ev.xbutton.x >= pager_x(g_dock_w) &&
                    ev.xbutton.x < pager_x(g_dock_w) + get_pager_width()) {
                    int total = desktop_count();
                int max_first = total - PAGER_TILES;
                if (max_first < 0) max_first = 0;
                pager_first += (ev.xbutton.button == Button4) ? -1 : 1;
                    if (pager_first < 0) pager_first = 0;
                    if (pager_first > max_first) pager_first = max_first;
                    redraw_dock();
                    continue;
                    }

                // Click on the panel itself
                int group_count = 0;
                AppGroup *groups = get_grouped_apps(display, &group_count);
                int item = hit_test(ev.xbutton.x, ev.xbutton.y, group_count);

                /*if (item == HIT_LAUNCHER) {
                    hide_popup(display);
                    launch_rofi();
                } else if (item == HIT_CCMENU) {
                    hide_popup(display);
                    launch_ccmenu();
                }*/
                if (item == HIT_LAUNCHER) {
                    hide_popup(display);
                    launch_rofi();
                    hover_item = HIT_NONE; // <-- Yeh line yahan jodhni hai
                } else if (item == HIT_CCMENU) {
                    hide_popup(display);
                    launch_ccmenu();
                    hover_item = HIT_NONE; // <-- Yahan bhi chahein toh add kar sakte hain
                }else if (item <= HIT_PAGER_BASE && item > HIT_PAGER_BASE - PAGER_TILES) {
                    hide_popup(display);
                    int slot = HIT_PAGER_BASE - item;
                    switch_desktop(pager_first + slot);
                } else if (item >= 0 && groups) {
                    AppGroup *g = &groups[item];

                    trigger_icon_bounce(item);
                    hide_popup(display);

                    if (g->window_count == 1) {
                        activate_window(display, g->windows[0]);
                    } else if (g->window_count > 1) {
                        current_window_cycle_index[item] =
                            (current_window_cycle_index[item] + 1) % g->window_count;
                        activate_window(display, g->windows[current_window_cycle_index[item]]);
                    }
                }

                free_groups(groups, group_count);
                redraw_dock();
            }
        }

        // Keep the clock current
        time_t now = time(NULL);
        struct tm tmv;
        localtime_r(&now, &tmv);
        if (tmv.tm_min != last_minute) {
            last_minute = tmv.tm_min;
            redraw_dock();
        }

        // ---- animation frame: step every spring, repaint only while something moves ----
        {
            struct timespec tn;
            clock_gettime(CLOCK_MONOTONIC, &tn);
            double dt = (tn.tv_sec - ts_prev.tv_sec) + (tn.tv_nsec - ts_prev.tv_nsec) / 1e9;
            ts_prev = tn;
            if (dt < 0.001) dt = 0.001;
            if (dt > 0.05) dt = 0.05;
            if (slept_idle) { dt = 1.0 / 60.0; slept_idle = 0; }   // woke from a long idle sleep
            int busy = anim_step(dt);
            if (busy || prev_busy) { g_anim_frame = 1; redraw_dock(); g_anim_frame = 0; }
            prev_busy = busy;
            popup_tick(dt);
        }

        gint64 now_us = g_get_monotonic_time();
        if (now_us - last_theme_poll >= 2000000) {   // every 2 s: did the user switch icon theme?
            last_theme_poll = now_us;
            if (icon_theme_check_changed()) redraw_dock();
        }

        // Sleep until the X server sends something. 60 fps only while something animates;
        // otherwise wake 4x/s (clock + theme check) instead of 60x/s forever.
        if (XPending(display)) continue;
        int animating = prev_busy || popup_mapped;
        struct pollfd pfd = { ConnectionNumber(display), POLLIN, 0 };
        poll(&pfd, 1, animating ? 16 : 250);
        slept_idle = !animating;
    }

    if (desktop_cache) {
        g_hash_table_destroy(desktop_cache);
    }
    if (icon_resolve_cache) {
        g_hash_table_destroy(icon_resolve_cache);
    }

    if (dock_cr) cairo_destroy(dock_cr);
    if (dock_surface) cairo_surface_destroy(dock_surface);
    XCloseDisplay(display);
    return 0;
}
