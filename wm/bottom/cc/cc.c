#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/statvfs.h>

#define MAIN_WIDTH 380
#define MAIN_HEIGHT 564

#define VIEW_MAIN 0
#define VIEW_WIFI 1
#define VIEW_BLUETOOTH 2

// ================= THEME (dock ke Material-3 palette se match) =================

#define WIN_RADIUS 20
#define PANEL_ALPHA 0.88 // chhota = zyada transparent, bara = zyada solid

#define COL_BG_TOP 0x0e0e13
#define COL_BG_BOTTOM 0x1e1c29
#define COL_SURFACE_HI 0x1e1d26
#define COL_TEXT 0xe6e0e9
#define COL_TEXT_SOFT 0xcac4d0
#define COL_TEXT_DIM 0x938f99
#define COL_ON_ACCENT 0x1f1750

#define COL_BLUE 0x00e5ff
#define COL_LAV 0xb388ff
#define COL_PINK 0xff2ec0
#define COL_MINT 0x39ffb0
#define COL_RED 0xffb4ab

#define UI_FONT "Rubik,Inter,Sans"

// slider track geometry (knob stays fully inside the window at 0% / 100%)
#define SL_X 23
#define SL_W 334

// ids returned by hit_test() (also used for hover highlighting)
enum {
  HIT_NONE = -1,
  HIT_ARROW0 = 4, // 4, 5 = chevron zone of Wi-Fi / Bluetooth tile
  HIT_VOL = 10,
  HIT_MIC = 11,
  HIT_LOGOUT = 20,
  HIT_RESTART = 21,
  HIT_POWEROFF = 22,
  HIT_BACK = 30,
  HIT_ITEM0 = 40,
  HIT_CARD = 60 // monitor card: click isi par panel band na ho
};

enum {
  ICON_WIFI, // 0..3 match the tile index
  ICON_BLUETOOTH,
  ICON_MOON,
  ICON_AIRPLANE,
  ICON_SPEAKER,
  ICON_MIC,
  ICON_LOGOUT,
  ICON_RESTART,
  ICON_POWER,
  ICON_CHEV_RIGHT,
  ICON_CHEV_LEFT
};

int current_view = VIEW_MAIN;
int hover_id = HIT_NONE;

typedef struct {
  int x, y, w, h;
  char label[32];
  char status[32];
  int active;
  int has_arrow;
  unsigned int accent;
} Tile;

Tile tiles[4] = {
  {15, 70, 170, 65, "Wi-Fi", "Checking...", 0, 1, COL_BLUE},
  {195, 70, 170, 65, "Bluetooth", "Checking...", 0, 1, COL_LAV},
  {15, 145, 170, 65, "Do Not Disturb", "Off", 0, 0, COL_PINK},
  {195, 145, 170, 65, "Airplane Mode", "Off", 0, 0, COL_MINT}
};

typedef struct {
  char name[64];
  char info[64];
} SubItem;

SubItem sub_items[10];
int sub_item_count = 0;

int volume_val = 75;
int mic_val = 60;
int is_dragging_vol = 0;
int is_dragging_mic = 0;

Visual *visual32 = NULL;
Colormap cmap32 = 0;
int depth32 = 0;

typedef struct {
  Display *d;
  Window w;
  Pixmap pix;
  GC gc;
  XftFont *title, *bold, *regular;
} UI;

typedef struct {
  Display *d;
  cairo_t *cr;
  XftDraw *xd;
  XftFont *title, *bold, *regular;
} Canvas;

void setup_32bit_visual(Display *d, int screen) {
  XVisualInfo vinfo;
  if (XMatchVisualInfo(d, screen, 32, TrueColor, &vinfo)) {
    visual32 = vinfo.visual;
    depth32 = vinfo.depth;
    cmap32 = XCreateColormap(d, RootWindow(d, screen), visual32, AllocNone);
  } else {
    visual32 = DefaultVisual(d, screen);
    depth32 = DefaultDepth(d, screen);
    cmap32 = DefaultColormap(d, screen);
  }
}

// ================= DRAWING PRIMITIVES =================

static void set_color(cairo_t *cr, unsigned int hex, double a) {
  cairo_set_source_rgba(cr, ((hex >> 16) & 0xff) / 255.0, ((hex >> 8) & 0xff) / 255.0, (hex & 0xff) / 255.0, a);
}

static void add_stop(cairo_pattern_t *p, double off, unsigned int hex, double a) {
  cairo_pattern_add_color_stop_rgba(p, off, ((hex >> 16) & 0xff) / 255.0, ((hex >> 8) & 0xff) / 255.0, (hex & 0xff) / 255.0, a);
}

static unsigned int mix_white(unsigned int hex, double t) {
  unsigned int r = (hex >> 16) & 0xff, g = (hex >> 8) & 0xff, b = hex & 0xff;
  r += (unsigned int)((255 - r) * t);
  g += (unsigned int)((255 - g) * t);
  b += (unsigned int)((255 - b) * t);
  return (r << 16) | (g << 8) | b;
}

static void rounded_path(cairo_t *cr, double x, double y, double w, double h, double r) {
  if (r > h / 2.0) r = h / 2.0;
  if (r > w / 2.0) r = w / 2.0;
  cairo_new_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2.0);
  cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
  cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
  cairo_close_path(cr);
}

static void fill_round(cairo_t *cr, double x, double y, double w, double h, double r, unsigned int hex, double a) {
  rounded_path(cr, x, y, w, h, r);
  set_color(cr, hex, a);
  cairo_fill(cr);
}

static void fill_round_grad(cairo_t *cr, double x, double y, double w, double h, double r, int horizontal,
                            unsigned int c1, double a1, unsigned int c2, double a2) {
  if (w < 1.0 || h < 1.0) return;
  cairo_pattern_t *p = horizontal ? cairo_pattern_create_linear(x, 0, x + w, 0)
                                  : cairo_pattern_create_linear(0, y, 0, y + h);
  add_stop(p, 0.0, c1, a1);
  add_stop(p, 1.0, c2, a2);
  rounded_path(cr, x, y, w, h, r);
  cairo_set_source(cr, p);
  cairo_fill(cr);
  cairo_pattern_destroy(p);
}

static void stroke_round(cairo_t *cr, double x, double y, double w, double h, double r, unsigned int hex, double a) {
  rounded_path(cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, r - 0.5);
  set_color(cr, hex, a);
  cairo_set_line_width(cr, 1.0);
  cairo_stroke(cr);
}

static void fill_circle(cairo_t *cr, double cx, double cy, double r, unsigned int hex, double a) {
  cairo_new_path(cr);
  cairo_arc(cr, cx, cy, r, 0, 2.0 * M_PI);
  set_color(cr, hex, a);
  cairo_fill(cr);
}

// ================= TEXT HELPERS =================

static int text_width(Display *d, XftFont *f, const char *text) {
  XGlyphInfo ext;
  XftTextExtentsUtf8(d, f, (const FcChar8 *)text, strlen(text), &ext);
  return ext.xOff;
}

// baseline that vertically centres a line of text around cy
static int baseline_center(XftFont *f, double cy) {
  return (int)(cy + (f->ascent - f->descent) / 2.0 + 0.5);
}

static void text_left(Canvas *c, XftFont *f, unsigned int hex, double a, int x, int y, const char *text) {
  // Xft/Render wants premultiplied colour
  XRenderColor rc;
  rc.red = (unsigned short)(((hex >> 16) & 0xff) * 257 * a);
  rc.green = (unsigned short)(((hex >> 8) & 0xff) * 257 * a);
  rc.blue = (unsigned short)((hex & 0xff) * 257 * a);
  rc.alpha = (unsigned short)(65535 * a);

  XftColor col;
  XftColorAllocValue(c->d, visual32, cmap32, &rc, &col);
  XftDrawStringUtf8(c->xd, &col, f, x, y, (const FcChar8 *)text, strlen(text));
  XftColorFree(c->d, visual32, cmap32, &col);
}

static void text_right(Canvas *c, XftFont *f, unsigned int hex, double a, int right, int y, const char *text) {
  text_left(c, f, hex, a, right - text_width(c->d, f, text), y, text);
}

static void text_center(Canvas *c, XftFont *f, unsigned int hex, double a, int cx, int y, const char *text) {
  text_left(c, f, hex, a, cx - text_width(c->d, f, text) / 2, y, text);
}

// draws text, cutting it with an ellipsis if it is wider than max_w
static void text_fit(Canvas *c, XftFont *f, unsigned int hex, double a, int x, int y, const char *text, int max_w) {
  char buf[160];
  snprintf(buf, sizeof(buf), "%s", text);

  if (text_width(c->d, f, buf) <= max_w) {
    text_left(c, f, hex, a, x, y, buf);
    return;
  }

  size_t len = strlen(buf);
  while (len > 0) {
    len--;
    while (len > 0 && ((unsigned char)buf[len] & 0xC0) == 0x80) len--; // stay on a UTF-8 boundary
    char tmp[170];
    snprintf(tmp, sizeof(tmp), "%.*s\xe2\x80\xa6", (int)len, buf);
    if (text_width(c->d, f, tmp) <= max_w) {
      text_left(c, f, hex, a, x, y, tmp);
      return;
    }
  }
}

// ================= ICONS (all drawn with Cairo, centred on cx, cy) =================

static void draw_icon(cairo_t *cr, int kind, double cx, double cy, double s, unsigned int hex, double a, int level) {
  cairo_save(cr);
  cairo_translate(cr, cx, cy);
  cairo_scale(cr, s, s);
  set_color(cr, hex, a);
  cairo_set_line_width(cr, 2.0);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_new_path(cr);

  switch (kind) {
  case ICON_WIFI:
    for (int i = 1; i <= 3; i++) {
      cairo_new_path(cr);
      cairo_arc(cr, 0, 5.5, i * 4.2, -3.0 * M_PI / 4.0, -M_PI / 4.0);
      cairo_stroke(cr);
    }
    cairo_new_path(cr);
    cairo_arc(cr, 0, 5.5, 1.5, 0, 2.0 * M_PI);
    cairo_fill(cr);
    break;

  case ICON_BLUETOOTH:
    cairo_move_to(cr, -4.2, -4.2);
    cairo_line_to(cr, 4.2, 4.2);
    cairo_line_to(cr, 0, 8);
    cairo_line_to(cr, 0, -8);
    cairo_line_to(cr, 4.2, -4.2);
    cairo_line_to(cr, -4.2, 4.2);
    cairo_stroke(cr);
    break;

  case ICON_MOON:
    // crescent = big disc with an offset disc cut out of it
    cairo_arc(cr, 3.6, -3.2, 6.4, 0, 2.0 * M_PI);
    cairo_rectangle(cr, -20, -20, 40, 40);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_clip(cr);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
    cairo_new_path(cr);
    cairo_arc(cr, 0, 0, 7.5, 0, 2.0 * M_PI);
    cairo_fill(cr);
    break;

  case ICON_AIRPLANE: {
    static const double pts[][2] = {
      {0, -10}, {1.6, -6.2}, {1.6, -2.4}, {10, 2.8}, {10, 5.2}, {1.6, 2.6}, {1.6, 6.6}, {4.4, 8.8}, {4.4, 10.4},
      {0, 9.2}, {-4.4, 10.4}, {-4.4, 8.8}, {-1.6, 6.6}, {-1.6, 2.6}, {-10, 5.2}, {-10, 2.8}, {-1.6, -2.4}, {-1.6, -6.2}
    };
    cairo_rotate(cr, M_PI / 4.0);
    cairo_scale(cr, 0.85, 0.85);
    cairo_move_to(cr, pts[0][0], pts[0][1]);
    for (size_t i = 1; i < sizeof(pts) / sizeof(pts[0]); i++) cairo_line_to(cr, pts[i][0], pts[i][1]);
    cairo_close_path(cr);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.2);
    cairo_stroke(cr);
    break;
  }

  case ICON_SPEAKER:
    cairo_translate(cr, -1.0, 0);
    cairo_move_to(cr, -7, -2.8);
    cairo_line_to(cr, -3.5, -2.8);
    cairo_line_to(cr, 0.5, -6.5);
    cairo_line_to(cr, 0.5, 6.5);
    cairo_line_to(cr, -3.5, 2.8);
    cairo_line_to(cr, -7, 2.8);
    cairo_close_path(cr);
    cairo_fill(cr);
    cairo_set_line_width(cr, 1.8);
    if (level <= 0) {
      cairo_move_to(cr, 3.5, -3);
      cairo_line_to(cr, 9, 3);
      cairo_move_to(cr, 9, -3);
      cairo_line_to(cr, 3.5, 3);
      cairo_stroke(cr);
    } else {
      for (int i = 1; i <= (level < 50 ? 1 : 2); i++) {
        cairo_new_path(cr);
        cairo_arc(cr, 0.5, 0, 3.2 + i * 3.0, -M_PI / 4.0, M_PI / 4.0);
        cairo_stroke(cr);
      }
    }
    break;

  case ICON_MIC:
    rounded_path(cr, -2.8, -8, 5.6, 10.5, 2.8);
    cairo_fill(cr);
    cairo_set_line_width(cr, 1.8);
    cairo_new_path(cr);
    cairo_arc(cr, 0, 0.5, 5.5, 0, M_PI);
    cairo_stroke(cr);
    cairo_move_to(cr, 0, 6);
    cairo_line_to(cr, 0, 9);
    cairo_move_to(cr, -3.5, 9);
    cairo_line_to(cr, 3.5, 9);
    cairo_stroke(cr);
    break;

  case ICON_LOGOUT:
    cairo_move_to(cr, -1, -7);
    cairo_line_to(cr, -7, -7);
    cairo_line_to(cr, -7, 7);
    cairo_line_to(cr, -1, 7);
    cairo_stroke(cr);
    cairo_move_to(cr, -3.5, 0);
    cairo_line_to(cr, 7.5, 0);
    cairo_stroke(cr);
    cairo_move_to(cr, 3.5, -4);
    cairo_line_to(cr, 7.5, 0);
    cairo_line_to(cr, 3.5, 4);
    cairo_stroke(cr);
    break;

  case ICON_RESTART: {
    double r = 6.5, th = 1.5 * M_PI - 0.35;
    cairo_arc(cr, 0, 0, r, -M_PI / 2.0 + 0.55, th);
    cairo_stroke(cr);
    // arrow head at the end of the arc
    double ex = r * cos(th), ey = r * sin(th);
    double tx = -sin(th), ty = cos(th), nx = -ty, ny = tx;
    cairo_new_path(cr);
    cairo_move_to(cr, ex + tx * 4.0, ey + ty * 4.0);
    cairo_line_to(cr, ex + nx * 3.4, ey + ny * 3.4);
    cairo_line_to(cr, ex - nx * 3.4, ey - ny * 3.4);
    cairo_close_path(cr);
    cairo_fill(cr);
    break;
  }

  case ICON_POWER:
    cairo_arc(cr, 0, 1, 6.8, -M_PI / 2.0 + 0.65, 1.5 * M_PI - 0.65);
    cairo_stroke(cr);
    cairo_move_to(cr, 0, -8);
    cairo_line_to(cr, 0, -0.5);
    cairo_stroke(cr);
    break;

  case ICON_CHEV_RIGHT:
    cairo_set_line_width(cr, 1.8);
    cairo_move_to(cr, -2.5, -5);
    cairo_line_to(cr, 2.5, 0);
    cairo_line_to(cr, -2.5, 5);
    cairo_stroke(cr);
    break;

  case ICON_CHEV_LEFT:
    cairo_set_line_width(cr, 1.8);
    cairo_move_to(cr, 2.5, -5);
    cairo_line_to(cr, -2.5, 0);
    cairo_line_to(cr, 2.5, 5);
    cairo_stroke(cr);
    break;
  }

  cairo_restore(cr);
}

// ================= SYSTEM HARDWARE LOGIC =================

void get_wifi_name(char *out_name, int max_len, int *is_active) {
  FILE *fp_radio = popen("timeout 1s nmcli radio wifi 2>/dev/null", "r");
  char radio_status[16] = {0};
  if (fp_radio) {
    if (fgets(radio_status, sizeof(radio_status), fp_radio) != NULL) {
      radio_status[strcspn(radio_status, "\r\n")] = 0;
    }
    pclose(fp_radio);
  }

  if (strstr(radio_status, "disabled") != NULL) {
    snprintf(out_name, max_len, "Off");
    *is_active = 0;
    return;
  }

  FILE *fp = popen("timeout 1s nmcli -t -f GENERAL.CONNECTION dev show 2>/dev/null | head -n 1 | cut -d':' -f2", "r");
  if (fp) {
    if (fgets(out_name, max_len, fp) != NULL) {
      out_name[strcspn(out_name, "\r\n")] = 0;
      if (strlen(out_name) > 0 && strcmp(out_name, "--") != 0) {
        *is_active = 1;
        pclose(fp);
        return;
      }
    }
    pclose(fp);
  }
  snprintf(out_name, max_len, "Disconnected");
  *is_active = 1;
}

void toggle_wifi(int current_state) {
  if (current_state) {
    system("timeout 1s nmcli radio wifi off 2>/dev/null &");
  } else {
    system("timeout 1s nmcli radio wifi on 2>/dev/null &");
  }
}

void get_bluetooth_name(char *out_name, int max_len, int *is_active) {
  FILE *fp = popen("timeout 0.2s bluetoothctl info 2>/dev/null | grep 'Name:' | cut -d' ' -f2-", "r");
  if (fp) {
    if (fgets(out_name, max_len, fp) != NULL) {
      out_name[strcspn(out_name, "\r\n")] = 0;
      if (strlen(out_name) > 0) {
        *is_active = 1;
        pclose(fp);
        return;
      }
    }
    pclose(fp);
  }
  snprintf(out_name, max_len, "Not connected");
  *is_active = 0;
}

void toggle_bluetooth(int current_state) {
  if (current_state) {
    system("timeout 1s bluetoothctl power off 2>/dev/null &");
  } else {
    system("timeout 1s bluetoothctl power on 2>/dev/null &");
  }
}

void get_dnd_status(char *out_name, int max_len, int *is_active) {
  FILE *fp = popen("timeout 1s dunstctl is-paused 2>/dev/null", "r");
  if (fp) {
    char buf[16] = {0};
    if (fgets(buf, sizeof(buf), fp) != NULL) {
      if (strstr(buf, "true") != NULL) {
        snprintf(out_name, max_len, "On");
        *is_active = 1;
        pclose(fp);
        return;
      }
    }
    pclose(fp);
  }
  snprintf(out_name, max_len, "Off");
  *is_active = 0;
}

void toggle_dnd() { system("dunstctl set-paused toggle 2>/dev/null"); }

void get_airplane_status(char *out_name, int max_len, int *is_active) {
  FILE *fp = popen("timeout 1s rfkill list 2>/dev/null | grep -i 'Soft blocked: no'", "r");
  if (fp) {
    char buf[64] = {0};
    if (fgets(buf, sizeof(buf), fp) == NULL) {
      snprintf(out_name, max_len, "On");
      *is_active = 1;
      pclose(fp);
      return;
    }
    pclose(fp);
  }
  snprintf(out_name, max_len, "Off");
  *is_active = 0;
}

void toggle_airplane(int current_state) {
  if (current_state) {
    system("timeout 1s rfkill unblock all 2>/dev/null &");
    system("timeout 1s nmcli radio all on 2>/dev/null &");
  } else {
    system("timeout 1s rfkill block all 2>/dev/null &");
  }
}

int get_system_volume() {
  int vol = 75;
  FILE *fp = popen("timeout 0.2s pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null", "r");
  if (fp) {
    char buf[256];
    if (fgets(buf, sizeof(buf), fp) != NULL) {
      char *pct = strchr(buf, '%');
      if (pct) {
        char *start = pct;
        while (start > buf && *(start - 1) >= '0' && *(start - 1) <= '9') start--;
        sscanf(start, "%d", &vol);
      }
    }
    pclose(fp);
  }
  return (vol < 0) ? 0 : (vol > 100) ? 100 : vol;
}

int get_system_mic() {
  int mic = 60;
  FILE *fp = popen("timeout 0.2s pactl get-source-volume @DEFAULT_SOURCE@ 2>/dev/null", "r");
  if (fp) {
    char buf[256];
    if (fgets(buf, sizeof(buf), fp) != NULL) {
      char *pct = strchr(buf, '%');
      if (pct) {
        char *start = pct;
        while (start > buf && *(start - 1) >= '0' && *(start - 1) <= '9') start--;
        sscanf(start, "%d", &mic);
      }
    }
    pclose(fp);
  }
  return (mic < 0) ? 0 : (mic > 100) ? 100 : mic;
}

void set_system_volume(int val) {
  char cmd[128];
  snprintf(cmd, sizeof(cmd), "pactl set-sink-volume @DEFAULT_SINK@ %d%% 2>/dev/null &", val);
  system(cmd);
}

void set_system_mic(int val) {
  char cmd[128];
  snprintf(cmd, sizeof(cmd), "pactl set-source-volume @DEFAULT_SOURCE@ %d%% 2>/dev/null &", val);
  system(cmd);
}

void update_device_statuses() {
  get_wifi_name(tiles[0].status, sizeof(tiles[0].status), &tiles[0].active);
  get_bluetooth_name(tiles[1].status, sizeof(tiles[1].status), &tiles[1].active);
  get_dnd_status(tiles[2].status, sizeof(tiles[2].status), &tiles[2].active);
  get_airplane_status(tiles[3].status, sizeof(tiles[3].status), &tiles[3].active);
}

void fetch_wifi_networks() {
  sub_item_count = 0;
  system("timeout 2s nmcli device wifi rescan 2>/dev/null &");
  FILE *fp = popen("timeout 2s nmcli -t -f ACTIVE,SSID dev wifi 2>/dev/null", "r");
  if (fp) {
    char buf[128];
    while (fgets(buf, sizeof(buf), fp) && sub_item_count < 6) {
      buf[strcspn(buf, "\r\n")] = 0;
      char *active = strtok(buf, ":");
      char *ssid = strtok(NULL, ":");
      if (ssid && strlen(ssid) > 0 && strcmp(ssid, "--") != 0) {
        snprintf(sub_items[sub_item_count].name, sizeof(sub_items[sub_item_count].name), "%s", ssid);
        snprintf(sub_items[sub_item_count].info, sizeof(sub_items[sub_item_count].info), "%s", (active && strcmp(active, "yes") == 0) ? "Connected" : "Available");
        sub_item_count++;
      }
    }
    pclose(fp);
  }
}

void fetch_bluetooth_devices() {
  sub_item_count = 0;
  FILE *fp = popen("timeout 1s bluetoothctl devices 2>/dev/null", "r");
  if (fp) {
    char buf[128];
    while (fgets(buf, sizeof(buf), fp) && sub_item_count < 6) {
      buf[strcspn(buf, "\r\n")] = 0;
      if (strncmp(buf, "Device ", 7) == 0) {
        char *mac = strtok(buf + 7, " ");
        char *name = strtok(NULL, "");
        if (name) {
          snprintf(sub_items[sub_item_count].name, sizeof(sub_items[sub_item_count].name), "%s", name);
          snprintf(sub_items[sub_item_count].info, sizeof(sub_items[sub_item_count].info), "%s", mac);
          sub_item_count++;
        }
      }
    }
    pclose(fp);
  }
}

// ================= SYSTEM MONITORS =================

#define HIST_N 48

static double cpu_hist[HIST_N];
static double cpu_pct = 0, ram_pct = 0, disk_pct = 0, aux_pct = 0;
static double ram_used_gb = 0, ram_total_gb = 0, disk_free_gb = 0;
static int has_battery = 0, bat_charging = 0, temp_c = 0;
static double net_down = 0, net_up = 0;
static char uptime_str[32] = "";
static unsigned long long prev_cpu_total = 0, prev_cpu_idle = 0, prev_rx = 0, prev_tx = 0;
static int net_primed = 0;
static struct timespec last_mon = {0, 0};

static double now_sec(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

static int read_int_file(const char *path, int *out) {
  FILE *f = fopen(path, "r");
  if (!f) return 0;
  int ok = (fscanf(f, "%d", out) == 1);
  fclose(f);
  return ok;
}

static void read_cpu(void) {
  FILE *f = fopen("/proc/stat", "r");
  if (!f) return;
  unsigned long long u, n, s, i, io, irq, sirq, st;
  if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &i, &io, &irq, &sirq, &st) == 8) {
    unsigned long long idle = i + io, total = u + n + s + i + io + irq + sirq + st;
    if (prev_cpu_total && total > prev_cpu_total) {
      double dt = (double)(total - prev_cpu_total), di = (double)(idle - prev_cpu_idle);
      cpu_pct = 100.0 * (1.0 - di / dt);
      if (cpu_pct < 0) cpu_pct = 0;
      if (cpu_pct > 100) cpu_pct = 100;
    }
    prev_cpu_total = total;
    prev_cpu_idle = idle;
  }
  fclose(f);
}

static void read_mem(void) {
  FILE *f = fopen("/proc/meminfo", "r");
  if (!f) return;
  char line[128];
  unsigned long long total = 0, avail = 0, v;
  while (fgets(line, sizeof(line), f)) {
    if (sscanf(line, "MemTotal: %llu kB", &v) == 1) total = v;
    else if (sscanf(line, "MemAvailable: %llu kB", &v) == 1) avail = v;
  }
  fclose(f);
  if (total > 0) {
    ram_total_gb = total / 1048576.0;
    ram_used_gb = (total - avail) / 1048576.0;
    ram_pct = 100.0 * (total - avail) / (double)total;
  }
}

static void read_disk(void) {
  struct statvfs sv;
  if (statvfs("/", &sv) != 0) return;
  double used = (double)(sv.f_blocks - sv.f_bfree) * sv.f_frsize;
  double avail = (double)sv.f_bavail * sv.f_frsize;
  if (used + avail > 0) disk_pct = 100.0 * used / (used + avail);
  disk_free_gb = avail / 1073741824.0;
}

// 4th gauge: battery agar laptop hai, warna CPU temperature
static void read_aux(void) {
  has_battery = 0;
  for (int i = 0; i < 4; i++) {
    char p[96];
    int cap;
    snprintf(p, sizeof(p), "/sys/class/power_supply/BAT%d/capacity", i);
    if (read_int_file(p, &cap)) {
      has_battery = 1;
      aux_pct = cap;
      snprintf(p, sizeof(p), "/sys/class/power_supply/BAT%d/status", i);
      FILE *f = fopen(p, "r");
      char st[32] = {0};
      if (f) {
        if (fgets(st, sizeof(st), f)) {}
        fclose(f);
      }
      bat_charging = (strncmp(st, "Charging", 8) == 0 || strncmp(st, "Full", 4) == 0);
      return;
    }
  }
  int best = 0;
  for (int i = 0; i < 10; i++) {
    char p[96];
    int t;
    snprintf(p, sizeof(p), "/sys/class/thermal/thermal_zone%d/temp", i);
    if (read_int_file(p, &t) && t / 1000 > best && t / 1000 < 120) best = t / 1000;
  }
  temp_c = best;
  aux_pct = best > 100 ? 100 : best;
}

static void read_net(double dt) {
  FILE *f = fopen("/proc/net/dev", "r");
  if (!f) return;
  char line[256];
  unsigned long long rx = 0, tx = 0;
  int ln = 0;
  while (fgets(line, sizeof(line), f)) {
    if (ln++ < 2) continue;
    char *colon = strchr(line, ':');
    if (!colon) continue;
    *colon = 0;
    char *name = line;
    while (*name == ' ') name++;
    if (!strcmp(name, "lo") || !strncmp(name, "docker", 6) || !strncmp(name, "veth", 4) || !strncmp(name, "br-", 3)) continue;
    unsigned long long r, t;
    if (sscanf(colon + 1, "%llu %*u %*u %*u %*u %*u %*u %*u %llu", &r, &t) == 2) {
      rx += r;
      tx += t;
    }
  }
  fclose(f);
  if (net_primed && dt > 0.05 && rx >= prev_rx && tx >= prev_tx) {
    net_down = (rx - prev_rx) / dt;
    net_up = (tx - prev_tx) / dt;
  }
  prev_rx = rx;
  prev_tx = tx;
  net_primed = 1;
}

static void read_uptime(void) {
  FILE *f = fopen("/proc/uptime", "r");
  double up = 0;
  if (f) {
    if (fscanf(f, "%lf", &up) != 1) up = 0;
    fclose(f);
  }
  int h = (int)(up / 3600), m = ((int)up % 3600) / 60;
  if (h >= 24) snprintf(uptime_str, sizeof(uptime_str), "up %dd %dh", h / 24, h % 24);
  else if (h > 0) snprintf(uptime_str, sizeof(uptime_str), "up %dh %dm", h, m);
  else snprintf(uptime_str, sizeof(uptime_str), "up %dm", m);
}

static void update_monitors(void) {
  double t = now_sec();
  double dt = last_mon.tv_sec ? t - (last_mon.tv_sec + last_mon.tv_nsec / 1e9) : 1.0;
  last_mon.tv_sec = (time_t)t;
  last_mon.tv_nsec = (long)((t - (double)(time_t)t) * 1e9);
  if (last_mon.tv_sec == 0) last_mon.tv_sec = 1;

  read_cpu();
  read_mem();
  read_disk();
  read_aux();
  read_net(dt);
  read_uptime();

  memmove(cpu_hist, cpu_hist + 1, sizeof(double) * (HIST_N - 1));
  cpu_hist[HIST_N - 1] = cpu_pct;
}

static int monitors_due(void) {
  double last = last_mon.tv_sec + last_mon.tv_nsec / 1e9;
  return now_sec() - last >= 1.0;
}

static void fmt_rate(char *out, size_t n, double bps) {
  if (bps < 1024.0) snprintf(out, n, "%.0f B/s", bps);
  else if (bps < 1048576.0) snprintf(out, n, "%.0f KB/s", bps / 1024.0);
  else snprintf(out, n, "%.1f MB/s", bps / 1048576.0);
}

// ================= HIT TESTING =================

static int in_rect(int mx, int my, int x, int y, int w, int h) {
  return mx >= x && mx <= x + w && my >= y && my <= y + h;
}

static int slider_from_x(int mx) {
  int v = ((mx - SL_X) * 100) / SL_W;
  return (v < 0) ? 0 : (v > 100) ? 100 : v;
}

int hit_test(int mx, int my) {
  if (current_view == VIEW_MAIN) {
    for (int i = 0; i < 4; i++) {
      if (in_rect(mx, my, tiles[i].x, tiles[i].y, tiles[i].w, tiles[i].h)) {
        if (tiles[i].has_arrow && mx >= tiles[i].x + tiles[i].w - 30) return HIT_ARROW0 + i;
        return i;
      }
    }
    if (in_rect(mx, my, 15, 245, 350, 30)) return HIT_VOL;
    if (in_rect(mx, my, 15, 295, 350, 30)) return HIT_MIC;
    for (int b = 0; b < 3; b++) {
      if (in_rect(mx, my, 15 + b * 120, 502, 110, 42)) return HIT_LOGOUT + b;
    }
    if (in_rect(mx, my, 15, 328, 350, 162)) return HIT_CARD;
  } else {
    if (in_rect(mx, my, 15, 50, 80, 30)) return HIT_BACK;
    for (int i = 0; i < sub_item_count; i++) {
      if (in_rect(mx, my, 15, 90 + i * 45, 350, 40)) return HIT_ITEM0 + i;
    }
  }
  return HIT_NONE;
}

// ================= RENDER ENGINE =================

static void accent_stops(cairo_pattern_t *p, double a) {
  cairo_pattern_add_color_stop_rgba(p, 0.0, 0.00, 0.90, 1.00, a); // neela
  cairo_pattern_add_color_stop_rgba(p, 0.5, 0.62, 0.40, 1.00, a); // lavender
  cairo_pattern_add_color_stop_rgba(p, 1.0, 1.00, 0.18, 0.75, a); // pink
}

static void draw_background(cairo_t *cr) {
  // pehle bilkul transparent, phir dock jaisa glass panel
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_rgba(cr, 0, 0, 0, 0);
  cairo_paint(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

  fill_round_grad(cr, 0, 0, MAIN_WIDTH, MAIN_HEIGHT, WIN_RADIUS, 0, COL_BG_TOP, PANEL_ALPHA - 0.04, COL_BG_BOTTOM, PANEL_ALPHA + 0.06);

  // halka rangeen glow (neela upar-left, pink neeche-right) taake glass mein depth aaye
  cairo_pattern_t *g1 = cairo_pattern_create_radial(50, 20, 0, 50, 20, 230);
  add_stop(g1, 0.0, COL_BLUE, 0.13);
  add_stop(g1, 1.0, COL_BLUE, 0.0);
  rounded_path(cr, 0, 0, MAIN_WIDTH, MAIN_HEIGHT, WIN_RADIUS);
  cairo_set_source(cr, g1);
  cairo_fill(cr);
  cairo_pattern_destroy(g1);

  cairo_pattern_t *g2 = cairo_pattern_create_radial(MAIN_WIDTH - 40, MAIN_HEIGHT - 30, 0, MAIN_WIDTH - 40, MAIN_HEIGHT - 30, 260);
  add_stop(g2, 0.0, COL_PINK, 0.11);
  add_stop(g2, 1.0, COL_PINK, 0.0);
  rounded_path(cr, 0, 0, MAIN_WIDTH, MAIN_HEIGHT, WIN_RADIUS);
  cairo_set_source(cr, g2);
  cairo_fill(cr);
  cairo_pattern_destroy(g2);

  // upar ka soft highlight
  cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, 120);
  add_stop(p, 0.0, 0xffffff, 0.06);
  add_stop(p, 1.0, 0xffffff, 0.0);
  rounded_path(cr, 0, 0, MAIN_WIDTH, MAIN_HEIGHT, WIN_RADIUS);
  cairo_set_source(cr, p);
  cairo_fill(cr);
  cairo_pattern_destroy(p);

  // dock jaisi accent-gradient border: naram glow + patli tez line
  const double lw[3] = {9.0, 5.0, 1.6};
  const double la[3] = {0.12, 0.28, 1.0};
  for (int i = 0; i < 3; i++) {
    cairo_pattern_t *ag = cairo_pattern_create_linear(0, 0, MAIN_WIDTH, 0);
    accent_stops(ag, la[i]);
    rounded_path(cr, 0.75, 0.75, MAIN_WIDTH - 1.5, MAIN_HEIGHT - 1.5, WIN_RADIUS - 0.75);
    cairo_set_source(cr, ag);
    cairo_set_line_width(cr, lw[i]);
    cairo_stroke(cr);
    cairo_pattern_destroy(ag);
  }
}

static void draw_tile(Canvas *c, int i) {
  cairo_t *cr = c->cr;
  Tile *t = &tiles[i];
  double x = t->x, y = t->y, w = t->w, h = t->h;
  int hov = (hover_id == i) || (hover_id == HIT_ARROW0 + i);
  int arrow_hov = (hover_id == HIT_ARROW0 + i);

  if (t->active) {
    fill_round_grad(cr, x, y, w, h, 18, 0, t->accent, 0.26, t->accent, 0.11);
    rounded_path(cr, x + 0.5, y + 0.5, w - 1, h - 1, 17.5);
    set_color(cr, t->accent, 0.18);
    cairo_set_line_width(cr, 5.0);
    cairo_stroke(cr);
    stroke_round(cr, x, y, w, h, 18, t->accent, 1.0);
  } else {
    fill_round(cr, x, y, w, h, 18, COL_SURFACE_HI, 0.60);
    stroke_round(cr, x, y, w, h, 18, 0xe6e0e9, 0.07);
  }
  if (hov) fill_round(cr, x, y, w, h, 18, 0xe6e0e9, 0.07);

  // icon badge: active = pastel rang + gehra icon (Material 3 style)
  double bcx = x + 30, bcy = y + h / 2.0;
  fill_circle(cr, bcx, bcy, 18, t->active ? t->accent : 0xe6e0e9, t->active ? 1.0 : 0.09);
  draw_icon(cr, i, bcx, bcy, 1.0, t->active ? COL_ON_ACCENT : COL_TEXT_SOFT, 1.0, 0);

  int tx = (int)x + 56;
  int max_w = (int)w - 56 - (t->has_arrow ? 34 : 12);
  text_fit(c, c->bold, COL_TEXT, 1.0, tx, (int)y + 29, t->label, max_w);
  text_fit(c, c->regular, t->active ? t->accent : COL_TEXT_DIM, 1.0, tx, (int)y + 47, t->status, max_w);

  if (t->has_arrow) {
    cairo_new_path(cr);
    cairo_move_to(cr, x + w - 30 + 0.5, y + 16);
    cairo_line_to(cr, x + w - 30 + 0.5, y + h - 16);
    set_color(cr, 0xe6e0e9, 0.12);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    draw_icon(cr, ICON_CHEV_RIGHT, x + w - 15, y + h / 2.0, 1.0, COL_TEXT, arrow_hov ? 1.0 : 0.6, 0);
  }
}

static void draw_slider(Canvas *c, int base_y, const char *label, int val, unsigned int col_a, unsigned int col_b,
                        int icon, int highlighted) {
  cairo_t *cr = c->cr;

  draw_icon(cr, icon, 23, base_y - 4, 1.0, COL_TEXT_SOFT, 1.0, val);
  text_left(c, c->bold, COL_TEXT, 1.0, 40, base_y, label);

  char pct[8];
  snprintf(pct, sizeof(pct), "%d%%", val);
  text_right(c, c->regular, COL_TEXT_DIM, 1.0, 365, base_y, pct);

  double ty = base_y + 14, th = 6;
  double kx = SL_X + SL_W * val / 100.0, ky = ty + th / 2.0;

  fill_round(cr, SL_X, ty, SL_W, th, 3, 0xe6e0e9, 0.13);
  fill_round_grad(cr, SL_X, ty, kx - SL_X, th, 3, 1, col_a, 0.95, col_b, 1.0);

  fill_circle(cr, kx, ky + 1.5, 9.5, 0x000000, 0.30); // shadow
  if (highlighted) fill_circle(cr, kx, ky, 13, col_b, 0.26); // halo
  fill_circle(cr, kx, ky, 8, 0xffffff, 1.0);
  fill_circle(cr, kx, ky, 3, col_b, 1.0);
}

static void draw_ring(Canvas *c, double cx, double cy, double r, double pct, unsigned int col, const char *center,
                      const char *label, const char *sub) {
  cairo_t *cr = c->cr;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;

  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_new_path(cr);
  cairo_arc(cr, cx, cy, r, 0, 2.0 * M_PI);
  set_color(cr, 0xe6e0e9, 0.09);
  cairo_set_line_width(cr, 5.0);
  cairo_stroke(cr);

  if (pct > 0.5) {
    double a0 = -M_PI / 2.0, a1 = a0 + 2.0 * M_PI * pct / 100.0;
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r, a0, a1);
    set_color(cr, col, 0.16); // glow
    cairo_set_line_width(cr, 9.0);
    cairo_stroke(cr);
    cairo_new_path(cr);
    cairo_arc(cr, cx, cy, r, a0, a1);
    set_color(cr, col, 1.0);
    cairo_set_line_width(cr, 5.0);
    cairo_stroke(cr);
  }

  text_center(c, c->bold, COL_TEXT, 1.0, (int)cx, baseline_center(c->bold, cy), center);
  text_center(c, c->bold, COL_TEXT_SOFT, 1.0, (int)cx, (int)(cy + r + 20), label);
  text_center(c, c->regular, COL_TEXT_DIM, 1.0, (int)cx, (int)(cy + r + 34), sub);
}

static void draw_net_arrow(cairo_t *cr, double cx, double cy, int up, unsigned int col) {
  double d = up ? -1.0 : 1.0;
  cairo_save(cr);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_set_line_width(cr, 1.8);
  set_color(cr, col, 1.0);
  cairo_new_path(cr);
  cairo_move_to(cr, cx, cy - 4.5 * d);
  cairo_line_to(cr, cx, cy + 4.5 * d);
  cairo_move_to(cr, cx - 3.2, cy + 1.3 * d);
  cairo_line_to(cr, cx, cy + 4.5 * d);
  cairo_line_to(cr, cx + 3.2, cy + 1.3 * d);
  cairo_stroke(cr);
  cairo_restore(cr);
}

static void draw_monitor_card(Canvas *c) {
  cairo_t *cr = c->cr;
  const double cx0 = 15, cy0 = 328, cw = 350, ch = 162;

  fill_round(cr, cx0, cy0, cw, ch, 18, COL_SURFACE_HI, 0.60);
  stroke_round(cr, cx0, cy0, cw, ch, 18, 0xe6e0e9, 0.07);

  text_left(c, c->bold, COL_TEXT, 1.0, 29, 349, "System Monitor");
  text_right(c, c->regular, COL_TEXT_DIM, 1.0, 351, 349, uptime_str);

  // 4 ring gauges
  char pc[16], sub[32];
  double gx[4] = {cx0 + cw / 8.0, cx0 + cw * 3 / 8.0, cx0 + cw * 5 / 8.0, cx0 + cw * 7 / 8.0};
  double gy = 388, gr = 23;

  snprintf(pc, sizeof(pc), "%d%%", (int)(cpu_pct + 0.5));
  snprintf(sub, sizeof(sub), "%d%% load", (int)(cpu_pct + 0.5));
  draw_ring(c, gx[0], gy, gr, cpu_pct, cpu_pct > 85 ? COL_RED : COL_BLUE, pc, "CPU", "load");

  snprintf(pc, sizeof(pc), "%d%%", (int)(ram_pct + 0.5));
  snprintf(sub, sizeof(sub), "%.1f/%.0f GB", ram_used_gb, ram_total_gb);
  draw_ring(c, gx[1], gy, gr, ram_pct, ram_pct > 85 ? COL_RED : COL_LAV, pc, "RAM", sub);

  snprintf(pc, sizeof(pc), "%d%%", (int)(disk_pct + 0.5));
  snprintf(sub, sizeof(sub), "%.0f GB free", disk_free_gb);
  draw_ring(c, gx[2], gy, gr, disk_pct, disk_pct > 90 ? COL_RED : COL_PINK, pc, "Disk", sub);

  if (has_battery) {
    snprintf(pc, sizeof(pc), "%d%%", (int)(aux_pct + 0.5));
    unsigned int bc = (!bat_charging && aux_pct <= 15) ? COL_RED : COL_MINT;
    draw_ring(c, gx[3], gy, gr, aux_pct, bc, pc, "Battery", bat_charging ? "Charging" : "On battery");
  } else {
    snprintf(pc, sizeof(pc), "%d\xc2\xb0", temp_c);
    draw_ring(c, gx[3], gy, gr, aux_pct, temp_c > 80 ? COL_RED : COL_MINT, pc, "Temp", "CPU");
  }

  // CPU history sparkline
  double bx = 27, by = 454, bw = 190, bh = 28;
  fill_round(cr, bx, by, bw, bh, 10, 0xffffff, 0.04);
  cairo_save(cr);
  rounded_path(cr, bx, by, bw, bh, 10);
  cairo_clip(cr);

  double step = (bw - 12) / (HIST_N - 1);
  cairo_new_path(cr);
  for (int i = 0; i < HIST_N; i++) {
    double px = bx + 6 + i * step;
    double py = by + bh - 4 - (cpu_hist[i] / 100.0) * (bh - 8);
    if (i == 0) cairo_move_to(cr, px, py);
    else cairo_line_to(cr, px, py);
  }
  cairo_path_t *line = cairo_copy_path(cr);
  cairo_line_to(cr, bx + 6 + (HIST_N - 1) * step, by + bh);
  cairo_line_to(cr, bx + 6, by + bh);
  cairo_close_path(cr);
  cairo_pattern_t *fp = cairo_pattern_create_linear(0, by, 0, by + bh);
  add_stop(fp, 0.0, COL_BLUE, 0.35);
  add_stop(fp, 1.0, COL_BLUE, 0.0);
  cairo_set_source(cr, fp);
  cairo_fill(cr);
  cairo_pattern_destroy(fp);

  cairo_new_path(cr);
  cairo_append_path(cr, line);
  cairo_path_destroy(line);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  set_color(cr, COL_BLUE, 1.0);
  cairo_set_line_width(cr, 1.5);
  cairo_stroke(cr);
  cairo_restore(cr);

  // network speeds
  char r1[24], r2[24];
  fmt_rate(r1, sizeof(r1), net_down);
  fmt_rate(r2, sizeof(r2), net_up);
  draw_net_arrow(cr, 238, 461, 0, COL_BLUE);
  draw_net_arrow(cr, 238, 476, 1, COL_PINK);
  text_right(c, c->regular, COL_TEXT_SOFT, 1.0, 351, 465, r1);
  text_right(c, c->regular, COL_TEXT_SOFT, 1.0, 351, 480, r2);
}

static void draw_footer_button(Canvas *c, int idx) {
  static const char *labels[3] = {"Logout", "Restart", "Power Off"};
  static const int icons[3] = {ICON_LOGOUT, ICON_RESTART, ICON_POWER};

  cairo_t *cr = c->cr;
  int bx = 15 + idx * 120, by = 502, bw = 110, bh = 42;
  int hov = (hover_id == HIT_LOGOUT + idx);
  int danger = (idx == 2);

  if (danger) {
    fill_round(cr, bx, by, bw, bh, bh / 2.0, COL_RED, hov ? 0.30 : 0.15);
    stroke_round(cr, bx, by, bw, bh, bh / 2.0, COL_RED, 0.38);
  } else {
    fill_round(cr, bx, by, bw, bh, bh / 2.0, COL_SURFACE_HI, hov ? 0.95 : 0.60);
    stroke_round(cr, bx, by, bw, bh, bh / 2.0, 0xe6e0e9, hov ? 0.16 : 0.08);
  }

  unsigned int fg = danger ? COL_RED : COL_TEXT_SOFT;
  int tw = text_width(c->d, c->bold, labels[idx]);
  int total = 16 + 7 + tw;
  int sx = bx + (bw - total) / 2;
  double cy = by + bh / 2.0;

  draw_icon(cr, icons[idx], sx + 8, cy, 1.0, fg, 1.0, 0);
  text_left(c, c->bold, fg, 1.0, sx + 23, baseline_center(c->bold, cy), labels[idx]);
}

static void draw_main_view(Canvas *c) {
  text_left(c, c->title, COL_TEXT, 1.0, 20, 34, "System Control");

  for (int i = 0; i < 4; i++) draw_tile(c, i);

  draw_slider(c, 240, "Volume", volume_val, COL_BLUE, COL_LAV, ICON_SPEAKER, is_dragging_vol || hover_id == HIT_VOL);
  draw_slider(c, 292, "Microphone", mic_val, COL_LAV, COL_PINK, ICON_MIC, is_dragging_mic || hover_id == HIT_MIC);

  draw_monitor_card(c);

  for (int b = 0; b < 3; b++) draw_footer_button(c, b);
}

static void draw_sub_view(Canvas *c) {
  cairo_t *cr = c->cr;
  int wifi = (current_view == VIEW_WIFI);
  unsigned int accent = wifi ? COL_BLUE : COL_LAV;

  text_left(c, c->title, COL_TEXT, 1.0, 20, 34, wifi ? "Wi-Fi Networks" : "Bluetooth Devices");

  // back button (pill)
  int back_hov = (hover_id == HIT_BACK);
  fill_round(cr, 15, 50, 80, 30, 15, COL_SURFACE_HI, back_hov ? 0.95 : 0.60);
  stroke_round(cr, 15, 50, 80, 30, 15, 0xe6e0e9, 0.10);
  draw_icon(cr, ICON_CHEV_LEFT, 32, 65, 1.0, COL_TEXT, 0.9, 0);
  text_left(c, c->bold, COL_TEXT, 1.0, 44, baseline_center(c->bold, 65), "Back");

  // list
  int start_y = 90;
  for (int i = 0; i < sub_item_count; i++) {
    int ry = start_y + i * 45;
    double cy = ry + 20;
    int connected = wifi && strcmp(sub_items[i].info, "Connected") == 0;

    if (connected) {
      fill_round_grad(cr, 15, ry, 350, 40, 20, 0, accent, 0.26, accent, 0.10);
      stroke_round(cr, 15, ry, 350, 40, 20, accent, 0.45);
    } else {
      fill_round(cr, 15, ry, 350, 40, 20, COL_SURFACE_HI, 0.60);
      stroke_round(cr, 15, ry, 350, 40, 20, 0xe6e0e9, 0.07);
    }
    if (hover_id == HIT_ITEM0 + i) fill_round(cr, 15, ry, 350, 40, 20, 0xe6e0e9, 0.07);

    fill_circle(cr, 38, cy, 12, connected ? accent : 0xe6e0e9, connected ? 1.0 : 0.09);
    draw_icon(cr, wifi ? ICON_WIFI : ICON_BLUETOOTH, 38, cy, 0.7, connected ? COL_ON_ACCENT : COL_TEXT_SOFT, 1.0, 0);

    int info_w;
    if (connected) {
      info_w = text_width(c->d, c->regular, "Connected") + 18;
      fill_round(cr, 352 - info_w, ry + 10, info_w, 20, 10, COL_MINT, 0.22);
      text_left(c, c->regular, 0xa8ecd9, 1.0, 352 - info_w + 9, baseline_center(c->regular, cy), "Connected");
    } else {
      info_w = text_width(c->d, c->regular, sub_items[i].info);
      text_right(c, c->regular, COL_TEXT_DIM, 1.0, 352, baseline_center(c->regular, cy), sub_items[i].info);
    }

    text_fit(c, c->bold, COL_TEXT, 1.0, 60, baseline_center(c->bold, cy), sub_items[i].name, 352 - info_w - 70);
  }

  if (sub_item_count == 0) {
    draw_icon(cr, wifi ? ICON_WIFI : ICON_BLUETOOTH, MAIN_WIDTH / 2.0, 185, 1.8, COL_TEXT, 0.22, 0);
    text_center(c, c->regular, COL_TEXT_DIM, 1.0, MAIN_WIDTH / 2, 240, wifi ? "No networks found / Wi-Fi unavailable" : "No paired devices / Bluetooth unavailable");
  }
}

void draw_ui(UI *ui) {
  Display *d = ui->d;
  cairo_surface_t *surface = cairo_xlib_surface_create(d, ui->pix, visual32, MAIN_WIDTH, MAIN_HEIGHT);
  cairo_t *cr = cairo_create(surface);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_BEST);

  Canvas cv;
  cv.d = d;
  cv.cr = cr;
  cv.xd = XftDrawCreate(d, ui->pix, visual32, cmap32);
  cv.title = ui->title;
  cv.bold = ui->bold;
  cv.regular = ui->regular;

  draw_background(cr);
  if (current_view == VIEW_MAIN) {
    draw_main_view(&cv);
  } else {
    draw_sub_view(&cv);
  }

  XftDrawDestroy(cv.xd);
  cairo_surface_flush(surface);
  cairo_destroy(cr);
  cairo_surface_destroy(surface);

  XCopyArea(d, ui->pix, ui->w, ui->gc, 0, 0, MAIN_WIDTH, MAIN_HEIGHT, 0, 0);
  XFlush(d);
}

// ================= MAIN EVENT LOOP =================

int main() {
  Display *d = XOpenDisplay(NULL);
  if (!d) {
    fprintf(stderr, "Error: Cannot open X Display\n");
    return 1;
  }

  int s = DefaultScreen(d);
  Window root = RootWindow(d, s);

  setup_32bit_visual(d, s);

  UI ui;
  memset(&ui, 0, sizeof(ui));
  ui.d = d;
  // Inter if installed, otherwise any Sans. rgba=none avoids colour fringes on the translucent background.
  ui.title = XftFontOpenName(d, s, UI_FONT ":pixelsize=16:weight=bold:rgba=none");
  ui.bold = XftFontOpenName(d, s, UI_FONT ":pixelsize=13:weight=bold:rgba=none");
  ui.regular = XftFontOpenName(d, s, UI_FONT ":pixelsize=11:rgba=none");

  volume_val = get_system_volume();
  mic_val = get_system_mic();
  update_device_statuses();
  update_monitors(); // baseline
  usleep(250000);
  update_monitors();

  int pos_x = DisplayWidth(d, s) - MAIN_WIDTH - 10;
  // int pos_y = DisplayHeight(d, s) - MAIN_HEIGHT - 60;
  int pos_y = 60;

  XSetWindowAttributes attr;
  attr.override_redirect = True;
  attr.colormap = cmap32;
  attr.background_pixel = 0;
  attr.border_pixel = 0;

  Window w = XCreateWindow(d, root, pos_x, pos_y, MAIN_WIDTH, MAIN_HEIGHT, 0,
                           depth32, InputOutput, visual32,
                           CWOverrideRedirect | CWColormap | CWBackPixel | CWBorderPixel, &attr);

  XSelectInput(d, w, ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask);
  XMapWindow(d, w);

  XGrabKeyboard(d, w, True, GrabModeAsync, GrabModeAsync, CurrentTime);
  XGrabPointer(d, w, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);

  ui.w = w;
  ui.gc = XCreateGC(d, w, 0, NULL);
  ui.pix = XCreatePixmap(d, w, MAIN_WIDTH, MAIN_HEIGHT, depth32);

  XEvent e;
  while (1) {
    // monitors har ~1 second mein refresh hote hain, chahe mouse hile ya na hile
    if (monitors_due()) {
      update_monitors();
      if (current_view == VIEW_MAIN) draw_ui(&ui);
    }
    if (!XPending(d)) {
      fd_set fds;
      FD_ZERO(&fds);
      FD_SET(ConnectionNumber(d), &fds);
      struct timeval tv = {0, 250000};
      select(ConnectionNumber(d) + 1, &fds, NULL, NULL, &tv);
      if (!XPending(d)) continue;
    }
    XNextEvent(d, &e);

    if (e.type == Expose) {
      draw_ui(&ui);
    }
    if (e.type == KeyPress) {
      break;
    }
    if (e.type == ButtonPress) {
      if (e.xbutton.button == 4 || e.xbutton.button == 5) continue;

      int mx = e.xbutton.x, my = e.xbutton.y;
      int id = hit_test(mx, my);
      if (id == HIT_NONE) break; // click outside any control closes the panel

      if (current_view == VIEW_MAIN) {
        if (id >= 0 && id < 4) {
          if (id == 0) toggle_wifi(tiles[0].active);
          else if (id == 1) toggle_bluetooth(tiles[1].active);
          else if (id == 2) toggle_dnd();
          else if (id == 3) toggle_airplane(tiles[3].active);

          update_device_statuses();
          draw_ui(&ui);
        } else if (id == HIT_ARROW0 || id == HIT_ARROW0 + 1) {
          if (id == HIT_ARROW0) {
            current_view = VIEW_WIFI;
            fetch_wifi_networks();
          } else {
            current_view = VIEW_BLUETOOTH;
            fetch_bluetooth_devices();
          }
          hover_id = HIT_NONE;
          draw_ui(&ui);
        } else if (id == HIT_VOL) {
          is_dragging_vol = 1;
          volume_val = slider_from_x(mx);
          set_system_volume(volume_val);
          draw_ui(&ui);
        } else if (id == HIT_MIC) {
          is_dragging_mic = 1;
          mic_val = slider_from_x(mx);
          set_system_mic(mic_val);
          draw_ui(&ui);
        } else if (id == HIT_LOGOUT) {
          system("pkill .");
          break;
        } else if (id == HIT_RESTART) {
          system("systemctl reboot || reboot");
          break;
        } else if (id == HIT_POWEROFF) {
          system("systemctl poweroff || poweroff");
          break;
        }
      } else {
        // Sub-view interaction
        if (id == HIT_BACK) {
          current_view = VIEW_MAIN;
          hover_id = hit_test(mx, my);
          draw_ui(&ui);
        } else if (id >= HIT_ITEM0) {
          int i = id - HIT_ITEM0;
          char cmd[128];
          if (current_view == VIEW_WIFI) {
            snprintf(cmd, sizeof(cmd), "nmcli device wifi connect \"%s\" &", sub_items[i].name);
            system(cmd);
          }
          current_view = VIEW_MAIN;
          hover_id = hit_test(mx, my);
          update_device_statuses();
          draw_ui(&ui);
        }
      }
    }

    if (e.type == MotionNotify) {
      int mx = e.xmotion.x, my = e.xmotion.y;

      if (is_dragging_vol) {
        int new_val = slider_from_x(mx);
        if (new_val != volume_val) {
          volume_val = new_val;
          set_system_volume(volume_val);
          draw_ui(&ui);
        }
      } else if (is_dragging_mic) {
        int new_val = slider_from_x(mx);
        if (new_val != mic_val) {
          mic_val = new_val;
          set_system_mic(mic_val);
          draw_ui(&ui);
        }
      } else {
        int id = hit_test(mx, my);
        if (id != hover_id) {
          hover_id = id;
          draw_ui(&ui);
        }
      }
    }

    if (e.type == ButtonRelease) {
      if (is_dragging_vol || is_dragging_mic) {
        is_dragging_vol = 0;
        is_dragging_mic = 0;
        draw_ui(&ui);
      }
    }
  }

  XUngrabPointer(d, CurrentTime);
  XUngrabKeyboard(d, CurrentTime);

  XFreePixmap(d, ui.pix);
  XFreeGC(d, ui.gc);
  XftFontClose(d, ui.title);
  XftFontClose(d, ui.bold);
  XftFontClose(d, ui.regular);
  XCloseDisplay(d);
  return 0;
}
