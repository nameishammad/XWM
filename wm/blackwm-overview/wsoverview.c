#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xrender.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib-xrender.h>
#include <cairo/cairo-xlib.h>
#include <cairo/cairo.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_CLIENTS 256
#define MAX_DESKTOPS 32
#define CARD_W 220
#define CARD_H 150
#define CARD_PAD 16
#define GROUP_PAD 24
#define DESKBAR_Y 22
#define DESKBAR_H 130
#define DESKBOX_PAD 14
#define DESKLABEL_H 24
#define PANEL_BOTTOM 18
#define PANEL_INNER_PAD 30
#define PANEL_RADIUS 16
#define LABEL_H 46
#define MINI_PAD 0
#define MINI_TITLE_H 16
#define MAIN_CARD_W 200
#define MAIN_CARD_H 180
#define MAIN_CARD_PAD 28
#define CARD_RADIUS 10.0
#define DESKBOX_RADIUS 8.0
#define DESKBOX_OPACITY 1.0
#define DESKBOX_OPACITY_SELECTED 1.0
#define DESKBOX_WIN_BACKING 0.0
#define MAIN_TOP_MARGIN 26
#define MAX_DESKTOP_NAMES 64
#define FRAME_INTERVAL_MS 16
#define ANIM_FRAME_INTERVAL_MS 16
#define SEL_ANIM_MS 240
#define FOC_ANIM_MS 220
#define LAUNCH_ANIM_MS 260
#define GRID_ANIM_MS 320
// Overview open/close: GNOME/KDE jesa ease-in-out zoom (cards window ki asal
// jagah se grid tak zoom-out hote hain, close par ulta zoom-in).
#define OV_OPEN_MS 340
#define OV_CLOSE_MS 300
#define OV_SRC_MIN_VISIBLE 0.35

typedef struct {
  Window win;
  char title[256];
  long desktop;
  cairo_surface_t *icon;
  int x, y, w, h;
  Pixmap thumb_pixmap;
  cairo_surface_t *thumb_surf;
  cairo_surface_t *thumb_cache; // animation ke dauran RAM snapshot (X readback nahi)
  int real_w, real_h;
  int real_x, real_y;
  Damage damage;
  struct timeval last_refresh;
  int redirected;
  int mini_x, mini_y, mini_w, mini_h;   // OUTER rect (frame/border samet kar)
  int cmini_x, cmini_y, cmini_w, cmini_h; // sirf client content ka rect
  int ext_l, ext_r, ext_t, ext_b;       // decoration/frame extents (real px)
  Window dialog_owner_win;
  int is_dialog;
  int dialog_owner_idx;
  // Workspace chhodte waqt ka TRUE local geometry/z-order (_WSO_SNAP property
  // se). Inactive reel workspace mein WM windows ko "parked" coordinates par
  // rakhta hai jo asal screen position nahi hoti, is liye asal state yahan se.
  int snap_valid;
  Window frame_win; // root-level frame (cache, XQueryTree har draw par na ho)
  int snap_x, snap_y, snap_w, snap_h, snap_z;
  int viewable;  // abhi X par IsViewable hai ya nahi
  int minimized; // iconified/hidden: overview boxes mein dikhani nahi
  // Open/close zoom animation ka source rect (window ki asal on-screen
  // jagah, root coordinates). ov_src_ok = 0 ho to card apne centre se
  // scale+fade hota hai.
  double ov_sx, ov_sy, ov_sw, ov_sh;
  int ov_src_ok;
} Client;

typedef struct {
  long id;
  char name[128];
  int x, y, w, h;
  int has_apps;
} Group;

static Display *dpy;
static Window root;
static Window overview;
static int scr;
static int sw, sh;
static cairo_surface_t *csurf;
static cairo_t *cr;
static cairo_surface_t *bufsurf;
static cairo_t *bcr;
static Pixmap init_bg_pm = None;
static Visual *root_visual;
static int have_composite = 0;
static int have_damage = 0;
static int damage_evt_base = 0, damage_err_base = 0;
static Window cm_owner_win = None;
static int became_cm = 0;
static cairo_surface_t *wallpaper_surf = NULL;
static cairo_surface_t *wallpaper_thumb_surf = NULL;
// wallpaper_surf ki ASAL pixel size (root pixmap / xwinwrap window ki).
// Ye screen (sw x sh) se alag ho sakti hai; isi farq se panel mein
// wallpaper zoom/crop hota tha, isliye sab jagah isi size se scale karte hain.
static int wallpaper_w = 0, wallpaper_h = 0;
// KDE/GNOME jesa blurred+dimmed full-screen background (sw x sh, cached).
static cairo_surface_t *wallpaper_blur_surf = NULL;
static int wallpaper_thumb_w = 0, wallpaper_thumb_h = 0;
// xwinwrap (ya kisi bhi override-redirect, full-screen "live wallpaper"
// window) ko live composite karne ke liye state. Aise wallpaper apps
// _XROOTPMAP_ID/ESETROOT_PMAP_ID atom set NAHI karte (wo sirf
// feh/nitrogen/hsetroot jese static wallpaper setter set karte hain),
// isliye sirf un atoms par bharosa karne se overview purani/default
// wallpaper dikhata reh jata hai jab xwinwrap chal raha ho.
static Window xwinwrap_win = None;
static Damage xwinwrap_damage = None;
static int need_redraw = 0;
// Live wallpaper ne naya frame diya (damage) magar thumbnail/blur abhi
// rebuild nahi hue. Damage handler ab sirf ye flag set karta hai; asal kaam
// draw se pehle ek hi dafa hota hai (service_live_wallpaper).
static int wp_dirty = 0;
// Blur ke 250ms throttle ki wajah se skip hua tha; baad mein dobara karna hai.
static int blur_stale = 0;
// Live wallpaper ke liye tunables (ms). Rebuild ab sasta hai (server-side
// downscale, 4K readback nahi), isliye thumbnail/panel ~20fps tak refresh.
#define WP_REBUILD_MS 50.0
#define WP_BLUR_MS 250.0
// Live wallpaper ka panel-size ka CPU cache. Draw pehle har frame par poora
// 4K xwinwrap pixmap X server se padhta tha (video thumbnails ki live
// preview isi se slow hoti thi). Ab draw is chhote cache se 1:1 blit karta
// hai; cache sirf service_live_wallpaper() mein, rate-limited, update hota
// hai.
static cairo_surface_t *wp_panel_surf = NULL;
static int wp_panel_w = 0, wp_panel_h = 0;
// Open/close crossfade ke liye FULL-SCREEN sharp wallpaper ka frozen RAM
// snapshot. Pehle har animation frame par live 4K xlib pixmap scale hokar
// paint hota tha (server readback) -> frame time upar neeche -> screen
// kapkapati thi. Ab animation shuru hone se pehle ek dafa banta hai.
static cairo_surface_t *wp_full_surf = NULL;
static int wp_full_dirty = 1;
static void build_wp_full(void);
// Thumbnail mipmaps (open/close zoom ke liye). BILINEAR se bade window ko
// bohot chhota karne par aliasing hoti hai jo har frame mein alag dikhti hai
// (shimmer). Har level exact aadha hota hai, isliye zoom ke dauran scale
// hamesha source ke 0.5..1.0 ke beech rehta hai -> bilinear bhi saaf.
#define THUMB_MIP_MAX 5
static cairo_surface_t *thumb_mips[MAX_CLIENTS][THUMB_MIP_MAX + 1];
static void warm_thumb_caches(void);
// Animation khatam hone ke baad live-wallpaper rebuild thori der rukta hai
// (settle) taake open ke ekdum baad thumbnail+panel+blur ka bhaari kaam
// jama hoke pop/hitch na de.
static struct timespec last_anim_ts = {0, 0};
#define WP_SETTLE_MS 400.0
static struct timespec last_draw_ts = {0, 0};
static int sel_anim_active = 0;
static struct timespec sel_anim_start_ts;
static double sel_anim_from_x, sel_anim_from_y, sel_anim_from_w,
    sel_anim_from_h;
static double sel_anim_to_x, sel_anim_to_y, sel_anim_to_w, sel_anim_to_h;
// Overview khulte waqt poori tarah fade+scale-in hone ke liye launch
// animation state (overview map hone k baad trigger hota hai).
static int launch_anim_active = 0;
static struct timespec launch_anim_start_ts;
// Main grid (skippy-xd wale window-card section) ke cards launch par ya
// desktop switch par pop-in (scale+fade) hone ke liye state.
static int grid_anim_active = 0;
static struct timespec grid_anim_start_ts;
// Window-card (picker) section ka selection frame: ek card se dosre card par
// slide karta hai (pehle seedha jump karta tha).
static int foc_have = 0, foc_anim_active = 0;
static struct timespec foc_ts;
static double foc_fx, foc_fy, foc_fw, foc_fh; // from
static double foc_tx, foc_ty, foc_tw, foc_th; // to
// Open animation ka clock pehle (bhaari) frame ke BAAD shuru hota hai.
static int ov_clock_arm = 0;
static Client clients[MAX_CLIENTS];
static int nclients = 0;
static Group groups[MAX_DESKTOPS];
static int ngroups = 0;
static long current_desktop = 0;
static long selected_desktop = 0;
static int have_desktops = 0;
static char desktop_names[MAX_DESKTOP_NAMES][128];
static int ndesktop_names = 0;
static Window active_window = None;
static Window last_focused[MAX_DESKTOPS];
static int deskbar_box_h = DESKBAR_H;
// Desktop boxes ki Y position (screen ke TOP par; layout_desktop_bar
// isay har dafa box_h ke hisaab se set karta hai).
static int deskbar_y = 600;
static int mini_hidden[MAX_CLIENTS];
// Har client ka REAL on-screen stacking rank (XQueryTree root ke
// bottom-to-top child order se). Chota rank = neeche, bara rank = upar.
// Ye load_stacking_order() mein bharta hai aur draw() deskbar mini-boxes
// ko isi asal Z-order ke mutabiq paint karta hai — is se popup/dialog ko
// hamesha "sab se upar" force nahi kiya jata, sirf jahan woh REAL screen
// par actually upar ho wahi upar dikhta hai.
static int client_stack_rank[MAX_CLIENTS];
static int debug_enabled = 0;
// Bisect switches: WSO_OFF=panel,deskbar,cards,fade ./wsoverview
// (sirf debugging ke liye: kaunsa hissa kapkapahat deta hai ye pakadne ko)
static const char *wso_off = NULL;
static int wso_is_off(const char *k) { return wso_off && strstr(wso_off, k); }
static int focused_client_idx = -1;
#define FOCUS_AREA_GRID 0
#define FOCUS_AREA_DESKBAR 1
static int focus_area = FOCUS_AREA_GRID;
static int dnd_active = 0;
static int dnd_moved = 0;
static int dnd_client_idx = -1;
static int dnd_press_x = 0, dnd_press_y = 0;
static int dnd_cur_x = 0, dnd_cur_y = 0;
// Tab keyboard modifier nahi hoti, isliye Tab+Arrow combo detect karne ke
// liye khud track karte hain ke Tab is waqt dabi hui hai ya nahi.
static int tab_held = 0;
#define DND_THRESHOLD 6
static Atom A_NET_CLIENT_LIST, A_NET_WM_DESKTOP, A_NET_WM_NAME, A_UTF8_STRING,
    A_NET_NUMBER_OF_DESKTOPS, A_NET_CURRENT_DESKTOP, A_NET_DESKTOP_NAMES,
    A_NET_ACTIVE_WINDOW, A_NET_WM_ICON, A_WM_NAME, A_XROOTPMAP_ID,
    A_ESETROOT_PMAP_ID, A_WM_LAST_FOCUS_PER_WS, A_WM_DIALOG_OWNER,
    A_WM_WORKSPACE_MODE, A_NET_FRAME_EXTENTS;

// Har workspace ka mode, wm.c se mila (0 = reel/slide, 1 = tiling,
// 2 = floating). -1 = abhi tak WM se pata nahi chala (property missing
// ya purana wm.c) - is surat mein safe default "sab windows dikhao"
// (tiling/floating jaisa) rakha jata hai, taake naya WM na hone par
// bhi purana visual barqarar rahe.
static int workspace_mode[MAX_DESKTOPS];

static Atom A_WSO_SNAP;
static Atom A_NET_WM_STATE, A_NET_WM_STATE_HIDDEN, A_WM_STATE;

static void init_atoms(void) {
  A_NET_CLIENT_LIST = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
  A_NET_WM_DESKTOP = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
  A_NET_WM_NAME = XInternAtom(dpy, "_NET_WM_NAME", False);
  A_UTF8_STRING = XInternAtom(dpy, "UTF8_STRING", False);
  A_NET_NUMBER_OF_DESKTOPS = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
  A_NET_CURRENT_DESKTOP = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
  A_NET_DESKTOP_NAMES = XInternAtom(dpy, "_NET_DESKTOP_NAMES", False);
  A_NET_ACTIVE_WINDOW = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
  A_NET_WM_ICON = XInternAtom(dpy, "_NET_WM_ICON", False);
  A_WM_NAME = XInternAtom(dpy, "WM_NAME", False);
  A_XROOTPMAP_ID = XInternAtom(dpy, "_XROOTPMAP_ID", False);
  A_ESETROOT_PMAP_ID = XInternAtom(dpy, "ESETROOT_PMAP_ID", False);
  A_WM_LAST_FOCUS_PER_WS = XInternAtom(dpy, "_WM_LAST_FOCUS_PER_WS", False);
  A_WM_DIALOG_OWNER = XInternAtom(dpy, "_WM_DIALOG_OWNER", False);
  A_WM_WORKSPACE_MODE = XInternAtom(dpy, "_WM_WORKSPACE_MODE", False);
  A_NET_FRAME_EXTENTS = XInternAtom(dpy, "_NET_FRAME_EXTENTS", False);
  A_WSO_SNAP = XInternAtom(dpy, "_WSO_SNAP", False);
  A_NET_WM_STATE = XInternAtom(dpy, "_NET_WM_STATE", False);
  A_NET_WM_STATE_HIDDEN = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
  A_WM_STATE = XInternAtom(dpy, "WM_STATE", False);
}

static unsigned char *get_prop(Window w, Atom prop, Atom type,
                               unsigned long *nitems_out) {
  Atom actual_type;
  int actual_format;
  unsigned long nitems, bytes_after;
  unsigned char *data = NULL;
  if (XGetWindowProperty(dpy, w, prop, 0, ~0L, False, type, &actual_type,
                         &actual_format, &nitems, &bytes_after,
                         &data) != Success) {
    return NULL;
  }
  if (actual_type == None) {
    if (data)
      XFree(data);
    return NULL;
  }
  if (nitems_out)
    *nitems_out = nitems;
  return data;
}

static void load_last_focus_from_wm(void) {
  if (A_WM_LAST_FOCUS_PER_WS == None)
    return;
  unsigned long n;
  unsigned char *data = get_prop(root, A_WM_LAST_FOCUS_PER_WS, XA_WINDOW, &n);
  if (!data) {
    if (debug_enabled)
      fprintf(stderr,
              "[wsoverview] _WM_LAST_FOCUS_PER_WS: property missing/empty\n");
    return;
  }
  Window *arr = (Window *)data;
  unsigned long count = n < (unsigned long)MAX_DESKTOPS ? n : MAX_DESKTOPS;
  for (unsigned long i = 0; i < count; i++) {
    if (arr[i] != None) {
      if (debug_enabled && last_focused[i] != arr[i])
        fprintf(stderr, "[wsoverview] last_focused[%lu]: 0x%lx -> 0x%lx\n", i,
                (unsigned long)last_focused[i], (unsigned long)arr[i]);
      last_focused[i] = arr[i];
    }
  }
  XFree(data);
}

static void load_workspace_modes_from_wm(void) {
  if (A_WM_WORKSPACE_MODE == None)
    return;
  unsigned long n;
  unsigned char *data = get_prop(root, A_WM_WORKSPACE_MODE, XA_CARDINAL, &n);
  if (!data) {
    if (debug_enabled)
      fprintf(stderr,
              "[wsoverview] _WM_WORKSPACE_MODE: property missing/empty\n");
    return;
  }
  long *arr = (long *)data;
  unsigned long count = n < (unsigned long)MAX_DESKTOPS ? n : MAX_DESKTOPS;
  for (unsigned long i = 0; i < count; i++) {
    if (debug_enabled && workspace_mode[i] != (int)arr[i])
      fprintf(stderr, "[wsoverview] workspace_mode[%lu]: %d -> %ld\n", i,
              workspace_mode[i], arr[i]);
    workspace_mode[i] = (int)arr[i];
  }
  XFree(data);
}

static Window get_dialog_owner(Window w) {
  unsigned long n;
  unsigned char *data = get_prop(w, A_WM_DIALOG_OWNER, XA_WINDOW, &n);
  if (!data || n < 1)
    return None;
  Window owner = *(Window *)data;
  XFree(data);
  return owner;
}

static char *get_window_title(Window w) {
  static char buf[256];
  unsigned long n;
  unsigned char *data = get_prop(w, A_NET_WM_NAME, A_UTF8_STRING, &n);
  if (data) {
    snprintf(buf, sizeof(buf), "%.*s", (int)n, (char *)data);
    XFree(data);
    return buf;
  }
  char *name = NULL;
  if (XFetchName(dpy, w, &name) && name) {
    snprintf(buf, sizeof(buf), "%s", name);
    XFree(name);
    return buf;
  }
  snprintf(buf, sizeof(buf), "(untitled)");
  return buf;
}

static cairo_surface_t *get_window_icon(Window w) {
  unsigned long n;
  unsigned char *raw = get_prop(w, A_NET_WM_ICON, XA_CARDINAL, &n);
  if (!raw)
    return NULL;
  unsigned long *data = (unsigned long *)raw;
  unsigned long i = 0;
  long best_w = 0, best_h = 0;
  unsigned long best_off = 0;

  while (i + 2 <= n) {
    unsigned long iw = data[i], ih = data[i + 1];
    if (iw == 0 || ih == 0 || i + 2 + iw * ih > n)
      break;
    if ((long)(iw * ih) > best_w * best_h) {
      best_w = iw;
      best_h = ih;
      best_off = i + 2;
    }
    i += 2 + iw * ih;
  }
  if (best_w == 0) {
    XFree(raw);
    return NULL;
  }

  cairo_surface_t *surf =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, best_w, best_h);
  unsigned char *dst = cairo_image_surface_get_data(surf);
  int stride = cairo_image_surface_get_stride(surf);
  for (long y = 0; y < best_h; y++) {
    uint32_t *row = (uint32_t *)(dst + y * stride);
    for (long x = 0; x < best_w; x++) {
      unsigned long px = data[best_off + y * best_w + x];
      row[x] = (uint32_t)px;
    }
  }
  cairo_surface_mark_dirty(surf);
  XFree(raw);
  return surf;
}

static cairo_surface_t *get_wallpaper_surface(void) {
  unsigned long n;
  unsigned char *data = get_prop(root, A_XROOTPMAP_ID, XA_PIXMAP, &n);
  if (!data)
    data = get_prop(root, A_ESETROOT_PMAP_ID, XA_PIXMAP, &n);
  if (!data)
    return NULL;

  Pixmap pm = *(Pixmap *)data;
  XFree(data);
  if (pm == None)
    return NULL;

  Window rr;
  int px, py;
  unsigned int pw, ph, pbw, pdepth;
  if (!XGetGeometry(dpy, pm, &rr, &px, &py, &pw, &ph, &pbw, &pdepth))
    return NULL;

  cairo_surface_t *surf =
      cairo_xlib_surface_create(dpy, pm, root_visual, pw, ph);
  if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surf);
    return NULL;
  }
  wallpaper_w = (int)pw;
  wallpaper_h = (int)ph;
  return surf;
}

static Window find_xwinwrap_window(void) {
  Window rroot, parent, *kids = NULL;
  unsigned int nkids = 0;
  Window found = None;
  if (!XQueryTree(dpy, root, &rroot, &parent, &kids, &nkids))
    return None;
  for (unsigned int i = 0; i < nkids; i++) {
    if (kids[i] == overview)
      continue;
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, kids[i], &wa))
      continue;
    if (!wa.override_redirect || wa.class == InputOnly)
      continue;
    if (wa.map_state != IsViewable)
      continue;
    if (wa.width < sw - 2 || wa.height < sh - 2)
      continue; // poori screen jaisi honi chahiye
    found = kids[i];
    break;
  }
  if (kids)
    XFree(kids);
  return found;
}

static int setup_live_wallpaper(void) {
  xwinwrap_win = find_xwinwrap_window();
  if (xwinwrap_win == None || !have_composite)
    return 0;

  XCompositeRedirectWindow(dpy, xwinwrap_win, CompositeRedirectAutomatic);
  // Map/Unmap/Resize par named pixmap purana (frozen) ho jata hai; in events
  // par pixmap dobara lena zaroori hai.
  XSelectInput(dpy, xwinwrap_win, StructureNotifyMask);

  XWindowAttributes wa;
  if (!XGetWindowAttributes(dpy, xwinwrap_win, &wa))
    return 0;

  Pixmap pm = XCompositeNameWindowPixmap(dpy, xwinwrap_win);
  if (pm == None)
    return 0;

  cairo_surface_t *surf =
      cairo_xlib_surface_create(dpy, pm, wa.visual, wa.width, wa.height);
  if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surf);
    return 0;
  }

  if (wallpaper_surf)
    cairo_surface_destroy(wallpaper_surf);
  wallpaper_surf = surf;
  wallpaper_w = wa.width;
  wallpaper_h = wa.height;

  if (have_damage)
    xwinwrap_damage = XDamageCreate(dpy, xwinwrap_win, XDamageReportNonEmpty);

  return 1;
}

// Ek surface ko dst_w x dst_h par bilinear filter se downscale karta hai.
static cairo_surface_t *downscale_image_surface(cairo_surface_t *src, int src_w,
                                                int src_h, int dst_w,
                                                int dst_h) {
  cairo_surface_t *dst =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dst_w, dst_h);
  cairo_t *cr = cairo_create(dst);
  cairo_scale(cr, (double)dst_w / (double)src_w, (double)dst_h / (double)src_h);
  cairo_set_source_surface(cr, src, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
  cairo_paint(cr);
  cairo_destroy(cr);
  return dst;
}

// ---- live wallpaper: server-side downscale (4K readback se bachao) -------
// Source (xlib pixmap) ko X server (XRender) par hi aadha-aadha karte hue
// tw x th tak laata hai. Har step exact 2x bilinear hota hai (= box filter),
// is liye quality mipmap jaisi rehti hai, magar 4K pixels client mein
// kheenchne nahi padte. Result xlib surface hota hai (chhota).
static cairo_surface_t *wp_xscale(cairo_surface_t *src, int src_w, int src_h,
                                  int tw, int th) {
  cairo_surface_t *cur = cairo_surface_reference(src);
  int cw = src_w, ch = src_h;
  while (cw / 2 >= tw && ch / 2 >= th) {
    int nw = cw / 2, nh = ch / 2;
    cairo_surface_t *nx =
        cairo_surface_create_similar(cur, CAIRO_CONTENT_COLOR, nw, nh);
    cairo_t *c = cairo_create(nx);
    cairo_scale(c, (double)nw / cw, (double)nh / ch);
    cairo_set_source_surface(c, cur, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_BILINEAR);
    cairo_pattern_set_extend(cairo_get_source(c), CAIRO_EXTEND_PAD);
    cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
    cairo_paint(c);
    cairo_destroy(c);
    cairo_surface_destroy(cur);
    cur = nx;
    cw = nw;
    ch = nh;
  }
  cairo_surface_t *out =
      cairo_surface_create_similar(cur, CAIRO_CONTENT_COLOR, tw, th);
  cairo_t *c = cairo_create(out);
  cairo_scale(c, (double)tw / cw, (double)th / ch);
  cairo_set_source_surface(c, cur, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_GOOD);
  cairo_pattern_set_extend(cairo_get_source(c), CAIRO_EXTEND_PAD);
  cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
  cairo_paint(c);
  cairo_destroy(c);
  cairo_surface_destroy(cur);
  return out;
}

// xlib surface (chhoti) ko CPU image surface mein 1:1 copy karta hai. dst
// NULL ho ya size alag ho to naya banata hai, warna wahi buffer reuse hota
// hai (har dafa bade malloc/page-fault se bachne ke liye).
static cairo_surface_t *wp_readback(cairo_surface_t *xs, int w, int h,
                                    cairo_surface_t *dst) {
  if (dst && (cairo_image_surface_get_width(dst) != w ||
              cairo_image_surface_get_height(dst) != h)) {
    cairo_surface_destroy(dst);
    dst = NULL;
  }
  if (!dst)
    dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *c = cairo_create(dst);
  cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_surface(c, xs, 0, 0);
  cairo_paint(c);
  cairo_destroy(c);
  return dst;
}

static void free_wp_panel(void) {
  if (wp_panel_surf) {
    cairo_surface_destroy(wp_panel_surf);
    wp_panel_surf = NULL;
  }
  wp_panel_w = wp_panel_h = 0;
}

// Panel ke size (pw x ph) ka sharp wallpaper cache. Sirf live wallpaper
// (xwinwrap) mein; static wallpaper ka raasta bilkul pehle jaisa hai.
static void build_wallpaper_panel(int pw, int ph) {
  if (!wallpaper_surf || xwinwrap_win == None || pw < 1 || ph < 1)
    return;
  int src_w = wallpaper_w > 0 ? wallpaper_w : sw;
  int src_h = wallpaper_h > 0 ? wallpaper_h : sh;
  cairo_surface_t *xs = wp_xscale(wallpaper_surf, src_w, src_h, pw, ph);
  if (wp_panel_surf && (wp_panel_w != pw || wp_panel_h != ph))
    free_wp_panel();
  wp_panel_surf = wp_readback(xs, pw, ph, wp_panel_surf);
  wp_panel_w = pw;
  wp_panel_h = ph;
  cairo_surface_destroy(xs);
}

// wallpaper_surf (full-res live X pixmap) ko ek dafa chhoti cached
// thumbnail image surface mein bana leta hai. Bade downscale ratio ko
// ek hi step mein karne se aliasing/quality loss hota hai, isliye
// baar baar aadha (mipmap style) karte hue target size tak pahunchte hain.
static void build_wallpaper_thumbnail(void) {
  if (wallpaper_thumb_surf) {
    cairo_surface_destroy(wallpaper_thumb_surf);
    wallpaper_thumb_surf = NULL;
  }
  if (!wallpaper_surf)
    return;

  int src_w = wallpaper_w > 0 ? wallpaper_w : sw;
  int src_h = wallpaper_h > 0 ? wallpaper_h : sh;
  const int target_w =
      480; // itni resolution kaafi hai chhote box previews ke liye
  int target_h = (int)((double)sh * target_w / (double)sw);
  if (target_h < 1)
    target_h = 1;

  if (xwinwrap_win != None) {
    // LIVE wallpaper: downscale X server par, sirf chhoti image wapas lo.
    int tw = sw <= target_w ? sw : target_w;
    int th = sw <= target_w ? sh : target_h;
    cairo_surface_t *xs = wp_xscale(wallpaper_surf, src_w, src_h, tw, th);
    wallpaper_thumb_surf = wp_readback(xs, tw, th, NULL);
    cairo_surface_destroy(xs);
    wallpaper_thumb_w = tw;
    wallpaper_thumb_h = th;
    return;
  }

  if (sw <= target_w) {
    // wallpaper already chhota hai, seedha snapshot le lo
    wallpaper_thumb_surf =
        downscale_image_surface(wallpaper_surf, src_w, src_h, sw, sh);
    wallpaper_thumb_w = sw;
    wallpaper_thumb_h = sh;
    return;
  }

  cairo_surface_t *cur = wallpaper_surf;
  int cur_w = src_w, cur_h = src_h, owns_cur = 0;

  while (cur_w / 2 >= target_w && cur_h / 2 >= target_h) {
    int nw = cur_w / 2, nh = cur_h / 2;
    cairo_surface_t *next = downscale_image_surface(cur, cur_w, cur_h, nw, nh);
    if (owns_cur)
      cairo_surface_destroy(cur);
    cur = next;
    owns_cur = 1;
    cur_w = nw;
    cur_h = nh;
  }

  wallpaper_thumb_surf =
      downscale_image_surface(cur, cur_w, cur_h, target_w, target_h);
  if (owns_cur)
    cairo_surface_destroy(cur);

  wallpaper_thumb_w = target_w;
  wallpaper_thumb_h = target_h;
}


// ---- KDE/GNOME style blurred background ------------------------------
static void blur_pass(unsigned char *d, int w, int h, int stride, int r) {
  unsigned char *tmp = malloc((size_t)stride * h);
  if (!tmp)
    return;
  int win = 2 * r + 1;
  // horizontal
  for (int y = 0; y < h; y++) {
    unsigned char *row = d + (size_t)y * stride;
    unsigned char *o = tmp + (size_t)y * stride;
    for (int ch = 0; ch < 4; ch++) {
      long sum = 0;
      for (int k = -r; k <= r; k++) {
        int xx = k < 0 ? 0 : (k >= w ? w - 1 : k);
        sum += row[xx * 4 + ch];
      }
      for (int x = 0; x < w; x++) {
        o[x * 4 + ch] = (unsigned char)(sum / win);
        int add = x + r + 1, sub = x - r;
        if (add >= w) add = w - 1;
        if (sub < 0) sub = 0;
        sum += row[add * 4 + ch] - row[sub * 4 + ch];
      }
    }
  }
  // vertical
  for (int x = 0; x < w; x++) {
    for (int ch = 0; ch < 4; ch++) {
      long sum = 0;
      for (int k = -r; k <= r; k++) {
        int yy = k < 0 ? 0 : (k >= h ? h - 1 : k);
        sum += tmp[(size_t)yy * stride + x * 4 + ch];
      }
      for (int y = 0; y < h; y++) {
        d[(size_t)y * stride + x * 4 + ch] = (unsigned char)(sum / win);
        int add = y + r + 1, sub = y - r;
        if (add >= h) add = h - 1;
        if (sub < 0) sub = 0;
        sum += tmp[(size_t)add * stride + x * 4 + ch] -
               tmp[(size_t)sub * stride + x * 4 + ch];
      }
    }
  }
  free(tmp);
}

// wallpaper thumbnail ko chhota karke gaussian-jesa blur (3x box blur) karta
// hai, phir poori screen size tak smooth upscale + halka dark overlay bake
// kar ke cache kar leta hai. Live wallpaper mein har frame par rebuild na ho
// is liye ~250ms throttle hai.
static void build_blurred_background(void) {
  static struct timespec last = {0, 0};
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  if (wallpaper_blur_surf) {
    double el = (now.tv_sec - last.tv_sec) * 1000.0 +
                (now.tv_nsec - last.tv_nsec) / 1e6;
    if (el < WP_BLUR_MS) {
      blur_stale = 1; // throttle ne roka: thori der baad dobara try karo
      return;
    }
  }
  last = now;
  blur_stale = 0;
  if (!wallpaper_thumb_surf)
    return;

  int bw = 160;
  int bh = (int)((double)sh * bw / (double)sw);
  if (bh < 1)
    bh = 1;
  cairo_surface_t *small = downscale_image_surface(
      wallpaper_thumb_surf, wallpaper_thumb_w, wallpaper_thumb_h, bw, bh);
  cairo_surface_flush(small);
  unsigned char *d = cairo_image_surface_get_data(small);
  int stride = cairo_image_surface_get_stride(small);
  if (d) {
    for (int p = 0; p < 3; p++)
      blur_pass(d, bw, bh, stride, 5);
    // 0.38 black dim ab chhoti (160px) image mein hi bake hota hai: pehle
    // poori sw x sh surface par alag se paint hota tha (extra 4K pass).
    for (int y = 0; y < bh; y++) {
      unsigned char *row = d + (size_t)y * stride;
      for (int x = 0; x < bw; x++) {
        row[x * 4 + 0] = (unsigned char)(row[x * 4 + 0] * 62 / 100);
        row[x * 4 + 1] = (unsigned char)(row[x * 4 + 1] * 62 / 100);
        row[x * 4 + 2] = (unsigned char)(row[x * 4 + 2] * 62 / 100);
      }
    }
    cairo_surface_mark_dirty(small);
  }

  // Purani sw x sh surface reuse hoti hai (33MB malloc/free + page faults
  // har rebuild par frame drop karte the).
  if (!wallpaper_blur_surf)
    wallpaper_blur_surf =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
  cairo_t *c = cairo_create(wallpaper_blur_surf);
  cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
  cairo_scale(c, (double)sw / bw, (double)sh / bh);
  cairo_set_source_surface(c, small, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_GOOD);
  cairo_pattern_set_extend(cairo_get_source(c), CAIRO_EXTEND_PAD);
  cairo_paint(c);
  cairo_destroy(c);
  cairo_surface_destroy(small);
}

static void free_thumb_mips_idx(int idx) {
  if (idx < 0 || idx >= MAX_CLIENTS)
    return;
  for (int k = 1; k <= THUMB_MIP_MAX; k++) {
    if (thumb_mips[idx][k]) {
      cairo_surface_destroy(thumb_mips[idx][k]);
      thumb_mips[idx][k] = NULL;
    }
  }
}

static void free_thumbnail(Client *c) {
  free_thumb_mips_idx((int)(c - clients));
  if (c->thumb_cache) {
    cairo_surface_destroy(c->thumb_cache);
    c->thumb_cache = NULL;
  }
  if (c->thumb_surf) {
    cairo_surface_destroy(c->thumb_surf);
    c->thumb_surf = NULL;
  }
  if (c->thumb_pixmap) {
    XFreePixmap(dpy, c->thumb_pixmap);
    c->thumb_pixmap = None;
  }
  if (c->damage) {
    XDamageDestroy(dpy, c->damage);
    c->damage = 0;
  }
}

static void get_window_thumbnail(Client *c) {
  c->thumb_pixmap = None;
  c->thumb_surf = NULL;
  c->damage = 0;
  if (!have_composite)
    return;

  XWindowAttributes wa;
  if (!XGetWindowAttributes(dpy, c->win, &wa))
    return;
  c->real_w = wa.width;
  c->real_h = wa.height;

  Window child;
  int rx, ry;
  if (XTranslateCoordinates(dpy, c->win, root, 0, 0, &rx, &ry, &child)) {
    c->real_x = rx;
    c->real_y = ry;
  } else {
    c->real_x = wa.x;
    c->real_y = wa.y;
  }

  if (!c->redirected) {
    XCompositeRedirectWindow(dpy, c->win, CompositeRedirectAutomatic);
    c->redirected = 1;
  }

  XSelectInput(dpy, c->win, StructureNotifyMask);

  if (wa.map_state != IsViewable)
    return;

  Pixmap pm = XCompositeNameWindowPixmap(dpy, c->win);
  if (pm == None)
    return;

  // Named pixmap mein X border bhi hota hai: size w+2bw x h+2bw aur
  // client content (bw,bw) se shuru hota hai.
  int bw = wa.border_width;
  int pw = wa.width + 2 * bw, ph = wa.height + 2 * bw;

  XRenderPictFormat *xrfmt = XRenderFindVisualFormat(dpy, wa.visual);
  cairo_surface_t *surf;
  if (xrfmt) {
    surf = cairo_xlib_surface_create_with_xrender_format(
        dpy, pm, ScreenOfDisplay(dpy, scr), xrfmt, pw, ph);
  } else {
    surf = cairo_xlib_surface_create(dpy, pm, wa.visual, pw, ph);
  }
  if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(surf);
    XFreePixmap(dpy, pm);
    return;
  }
  // source ke taur par (0,0) = client content ka pehla pixel
  cairo_surface_set_device_offset(surf, bw, bw);
  c->thumb_pixmap = pm;
  c->thumb_surf = surf;

  if (have_damage) {
    c->damage = XDamageCreate(dpy, c->win, XDamageReportNonEmpty);
  }
}

// Wallpaper (static ya live/xwinwrap) ko scratch se dobara detect aur
// load karta hai: purana damage/redirect/surfaces saaf karta hai, phir
// live window dhoondta hai, na mile to root pixmap par fallback karta hai.
static void reload_wallpaper(void) {
  if (xwinwrap_damage != None) {
    XDamageDestroy(dpy, xwinwrap_damage);
    xwinwrap_damage = None;
  }
  if (xwinwrap_win != None) {
    // window gayab ho chuki ho to x_error_handler error ignore kar deta hai
    XCompositeUnredirectWindow(dpy, xwinwrap_win, CompositeRedirectAutomatic);
    xwinwrap_win = None;
  }
  if (wallpaper_surf) {
    cairo_surface_destroy(wallpaper_surf);
    wallpaper_surf = NULL;
  }
  // blur ka 250ms throttle bypass karne ke liye purana blur hata do
  if (wallpaper_blur_surf) {
    cairo_surface_destroy(wallpaper_blur_surf);
    wallpaper_blur_surf = NULL;
  }
  free_wp_panel();
  wp_full_dirty = 1;
  wallpaper_w = wallpaper_h = 0;
  if (!setup_live_wallpaper()) {
    xwinwrap_win = None;
    wallpaper_surf = get_wallpaper_surface();
  }
  build_wallpaper_thumbnail();
  build_blurred_background();
  need_redraw = 1;
}

// Har ~1s baad chalta hai: naya live wallpaper (xwinwrap) start/stop/badla
// ho ya uski size badli ho to reload_wallpaper() chala deta hai.
static void check_wallpaper_change(void) {
  Window w = find_xwinwrap_window();
  int reload = 0;
  if (w != xwinwrap_win) {
    reload = 1;
  } else if (w != None) {
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, w, &wa) || wa.width != wallpaper_w ||
        wa.height != wallpaper_h)
      reload = 1;
  }
  if (reload)
    reload_wallpaper();
}

// Draw se pehle chalta hai: live wallpaper ke naye frame se thumbnail aur
// blur ek hi dafa (coalesced) rebuild karta hai, chahe is dauran kitne hi
// damage events aaye hon.
static int any_anim_active(void);
static void panel_rect(int *x, int *y, int *w, int *h);
static void service_live_wallpaper(void) {
  // Open/close/grid animation ke dauran bhaari rebuild nahi (draw ke paas
  // purane cache se mismatch ho to asal live paint par fallback hai).
  if (any_anim_active()) {
    clock_gettime(CLOCK_MONOTONIC, &last_anim_ts);
    return;
  }
  {
    struct timespec sn;
    clock_gettime(CLOCK_MONOTONIC, &sn);
    double since = (sn.tv_sec - last_anim_ts.tv_sec) * 1000.0 +
                   (sn.tv_nsec - last_anim_ts.tv_nsec) / 1e6;
    if (since < WP_SETTLE_MS)
      return; // animation abhi abhi khatam hui: rebuild thori der baad
  }

  if (xwinwrap_win == None) {
    // static wallpaper: panel cache ki zaroorat nahi
    if (wp_panel_surf)
      free_wp_panel();
  } else if (wallpaper_surf) {
    // layout badla (panel ka size alag) to cache naya banao
    int px, py, pw, ph;
    panel_rect(&px, &py, &pw, &ph);
    if (!wp_panel_surf || wp_panel_w != pw || wp_panel_h != ph) {
      cairo_surface_flush(wallpaper_surf);
      cairo_surface_mark_dirty(wallpaper_surf);
      build_wallpaper_panel(pw, ph);
      wp_dirty = 0;
      blur_stale = 1;
      return; // bhaari kaam is frame mein ho gaya
    }
  }

  if (wp_dirty) {
    static struct timespec last_thumb = {0, 0};
    struct timespec tn;
    clock_gettime(CLOCK_MONOTONIC, &tn);
    double tel = (tn.tv_sec - last_thumb.tv_sec) * 1000.0 +
                 (tn.tv_nsec - last_thumb.tv_nsec) / 1e6;
    if (tel >= WP_REBUILD_MS) {
      last_thumb = tn;
      wp_dirty = 0;
      if (wallpaper_surf) {
        cairo_surface_flush(wallpaper_surf);
        cairo_surface_mark_dirty(wallpaper_surf);
      }
      build_wallpaper_thumbnail();
      if (xwinwrap_win != None) {
        int px, py, pw, ph;
        panel_rect(&px, &py, &pw, &ph);
        build_wallpaper_panel(pw, ph);
      }
      // Blur isi frame mein NAHI: wo agli (halki) frame mein hoga, taake
      // ek hi frame par saara kaam jama hoke hitch na de.
      blur_stale = 1;
      return;
    }
  }
  if (blur_stale)
    build_blurred_background();
}

static void refresh_client_pixmap(Client *c) {
  free_thumbnail(c);
  get_window_thumbnail(c);
}

static void refresh_thumbnail(Client *c) {
  if (!c->thumb_surf)
    return;

  cairo_surface_flush(c->thumb_surf);
  cairo_surface_mark_dirty(c->thumb_surf);
}

static void load_desktop_names(void) {
  ndesktop_names = 0;
  unsigned long n;
  unsigned char *data = get_prop(root, A_NET_DESKTOP_NAMES, A_UTF8_STRING, &n);
  if (!data)
    return;
  char *p = (char *)data;
  unsigned long used = 0;
  while (used < n && ndesktop_names < MAX_DESKTOP_NAMES) {
    size_t len = strnlen(p, n - used);
    snprintf(desktop_names[ndesktop_names],
             sizeof(desktop_names[ndesktop_names]), "%.*s", (int)len, p);
    ndesktop_names++;
    p += len + 1;
    used += len + 1;
  }
  XFree(data);
}

static long get_window_desktop(Window w) {
  unsigned long n;
  unsigned char *data = get_prop(w, A_NET_WM_DESKTOP, XA_CARDINAL, &n);
  if (!data)
    return -1;
  long d = *(long *)data;
  XFree(data);
  return d;
}

// clients[] ka order _NET_CLIENT_LIST (mapping/launch order) se aata hai,
// jo REAL screen stacking (Z-order) nahi hota. Ye function XQueryTree se
// root ke bachon ka asal bottom-to-top stacking order leta hai aur har
// client ko uska real rank de deta hai, taake deskbar mini-boxes windows
// ko unki asal on-screen stacking ke mutabiq draw kar sakein (na ke
// launch-order ya "dialog hamesha sab se upar" wale forced rule se).
static void load_stacking_order(void) {
  for (int i = 0; i < nclients; i++)
    client_stack_rank[i] = i; // fallback: purana mapping-order behavior

  Window rroot, parent, *kids = NULL;
  unsigned int nkids = 0;
  if (!XQueryTree(dpy, root, &rroot, &parent, &kids, &nkids))
    return;

  // Reparenting WM mein root ke bachon mein client nahi, uska FRAME hota hai.
  // Is liye har client ka root-level ancestor (frame) nikalte hain, warna
  // rank fallback (launch order) par reh jata tha aur stack galat banta tha.
  Window top_of[MAX_CLIENTS];
  for (int i = 0; i < nclients; i++) {
    // Frame ek dafa nikal kar cache karte hain: draw() har frame load_stacking_
    // order() chalata hai, aur har client ke liye XQueryTree round-trips se
    // redraw/animation slow ho jati.
    if (clients[i].frame_win == None) {
      Window w = clients[i].win;
      for (int depth = 0; depth < 8; depth++) {
        Window r, p, *k2 = NULL;
        unsigned int n2 = 0;
        if (!XQueryTree(dpy, w, &r, &p, &k2, &n2))
          break;
        if (k2)
          XFree(k2);
        if (p == None || p == r)
          break;
        w = p;
      }
      clients[i].frame_win = w;
    }
    top_of[i] = clients[i].frame_win;
  }

  // kids[] bottom-to-top order mein aata hai — jitni baad mein window
  // mile utni hi real screen par upar (front) hoti hai.
  for (unsigned int k = 0; k < nkids; k++) {
    for (int i = 0; i < nclients; i++) {
      if (clients[i].win == kids[k] || top_of[i] == kids[k]) {
        client_stack_rank[i] = (int)k;
        break;
      }
    }
  }
  if (kids)
    XFree(kids);
}

// Minimized (iconified) windows ko overview boxes se bahar rakhne ke liye.
// Pehle inka koi check nahi tha: minimized window ki real_x/real_y screen ke
// andar hi rehti hai (aur snapshot mein bhi save ho jati thi), is liye wo
// thumbnail na hone par dark rect ban kar doosri apps ke UPAR nazar aati thi.
//  1) _NET_WM_STATE_HIDDEN  (EWMH: minimized ki canonical nishani)
//  2) WM_STATE == IconicState
//  3) reel workspace mein window unmapped ho (jabke us workspace ki kuch
//     doosri windows mapped hain => WM unmap nahi, parked rakhta hai, to
//     unmapped matlab minimized)
static int client_state_hidden(Client *c) {
  unsigned long n = 0;
  unsigned char *d = get_prop(c->win, A_NET_WM_STATE, XA_ATOM, &n);
  if (d) {
    Atom *a = (Atom *)d;
    for (unsigned long k = 0; k < n; k++) {
      if (a[k] == A_NET_WM_STATE_HIDDEN) {
        XFree(d);
        return 1;
      }
    }
    XFree(d);
  }
  n = 0;
  d = get_prop(c->win, A_WM_STATE, A_WM_STATE, &n);
  if (d) {
    long st = n > 0 ? *(long *)d : 1;
    XFree(d);
    if (st == 3) // IconicState
      return 1;
  }
  return 0;
}

static void update_minimized_flags(void) {
  int desk_has_view[MAX_DESKTOPS];
  memset(desk_has_view, 0, sizeof desk_has_view);
  for (int i = 0; i < nclients; i++) {
    XWindowAttributes wa;
    clients[i].viewable =
        (XGetWindowAttributes(dpy, clients[i].win, &wa) &&
         wa.map_state == IsViewable);
    long d = clients[i].desktop;
    if (clients[i].viewable && d >= 0 && d < MAX_DESKTOPS)
      desk_has_view[d] = 1;
  }
  for (int i = 0; i < nclients; i++) {
    Client *c = &clients[i];
    long d = c->desktop;
    int reel = (d >= 0 && d < MAX_DESKTOPS && workspace_mode[d] == 0);
    int live = (have_desktops && d == current_desktop);
    int unmapped_min = (!c->viewable && reel && (live || desk_has_view[d]));
    c->minimized = client_state_hidden(c) || unmapped_min;
    mini_hidden[i] = c->minimized;
  }
}

#define WSO_SNAP_MAGIC 0x57534f31UL
#define WSO_SNAP_N 7

// Har client par saved snapshot padho: [magic, desktop, x, y, w, h, z].
// Sirf tab valid jab magic match kare aur window abhi bhi usi desktop par ho.
static void load_snapshots(void) {
  for (int i = 0; i < nclients; i++) {
    Client *c = &clients[i];
    c->snap_valid = 0;
    c->frame_win = None;
    if (A_WSO_SNAP == None)
      continue;
    unsigned long n = 0;
    unsigned char *d = get_prop(c->win, A_WSO_SNAP, XA_CARDINAL, &n);
    if (!d)
      continue;
    if (n >= WSO_SNAP_N) {
      unsigned long *v = (unsigned long *)d;
      if ((v[0] & 0xffffffffUL) == WSO_SNAP_MAGIC &&
          (long)(int)(unsigned int)(v[1] & 0xffffffffUL) == c->desktop) {
        c->snap_x = (int)(unsigned int)(v[2] & 0xffffffffUL);
        c->snap_y = (int)(unsigned int)(v[3] & 0xffffffffUL);
        c->snap_w = (int)(unsigned int)(v[4] & 0xffffffffUL);
        c->snap_h = (int)(unsigned int)(v[5] & 0xffffffffUL);
        c->snap_z = (int)(unsigned int)(v[6] & 0xffffffffUL);
        c->snap_valid = 1;
        // Window snapshot ke baad resize hui ho (mpv/Firefox popup aksar
        // ho jate hain) to top-left snapshot ka, size mojooda rakho, taake
        // visibility test aur layout ek hi rect par chalein.
        if (c->real_w > 0 && c->real_h > 0 &&
            (c->snap_w != c->real_w || c->snap_h != c->real_h)) {
          if (debug_enabled)
            fprintf(stderr,
                    "[wsoverview] snapshot stale size win=0x%lx snap=%dx%d "
                    "real=%dx%d\n",
                    (unsigned long)c->win, c->snap_w, c->snap_h, c->real_w,
                    c->real_h);
          c->snap_w = c->real_w;
          c->snap_h = c->real_h;
        }
      }
    }
    XFree(d);
  }
}

// Overview khulte hi LIVE (current) reel workspace ki windows ka asal
// on-screen geometry + real stacking rank har window par save kar do. Jab
// user is workspace se chala jata hai to WM windows ko parked karta hai aur
// asal position/off-screen state kho jati hai; baad mein doosre workspaces ke
// boxes isi snapshot se "same to same" screen jaisa dikhate hain.
static void save_live_snapshot(void) {
  if (A_WSO_SNAP == None || !have_desktops || current_desktop < 0 ||
      current_desktop >= MAX_DESKTOPS || workspace_mode[current_desktop] != 0)
    return;
  load_stacking_order();
  update_minimized_flags();
  for (int i = 0; i < nclients; i++) {
    Client *c = &clients[i];
    if (c->desktop != current_desktop || c->real_w <= 0 || c->real_h <= 0 ||
        c->minimized)
      continue;
    long v[WSO_SNAP_N];
    v[0] = (long)WSO_SNAP_MAGIC;
    v[1] = (long)c->desktop;
    v[2] = (long)c->real_x;
    v[3] = (long)c->real_y;
    v[4] = (long)c->real_w;
    v[5] = (long)c->real_h;
    v[6] = (long)client_stack_rank[i];
    XChangeProperty(dpy, c->win, A_WSO_SNAP, XA_CARDINAL, 32, PropModeReplace,
                    (unsigned char *)v, WSO_SNAP_N);
  }
  XFlush(dpy);
}

static void load_clients(void) {
  unsigned long n;
  unsigned char *data = get_prop(root, A_NET_CLIENT_LIST, XA_WINDOW, &n);
  nclients = 0;
  if (data) {
    Window *wins = (Window *)data;
    for (unsigned long i = 0; i < n && nclients < MAX_CLIENTS; i++) {
      XWindowAttributes wa;
      if (!XGetWindowAttributes(dpy, wins[i], &wa))
        continue;
      if (wa.override_redirect)
        continue;
      Client *c = &clients[nclients++];
      c->win = wins[i];
      snprintf(c->title, sizeof(c->title), "%s", get_window_title(wins[i]));
      c->desktop = get_window_desktop(wins[i]);

      Window child;
      int rx, ry;

      if (XTranslateCoordinates(dpy, c->win, root, 0, 0, &rx, &ry, &child)) {

        c->real_x = rx;
        c->real_y = ry;

      } else {

        c->real_x = wa.x;
        c->real_y = wa.y;
      }

      c->real_w = wa.width;
      c->real_h = wa.height;
      c->icon = get_window_icon(wins[i]);
      c->dialog_owner_win = get_dialog_owner(wins[i]);
      c->is_dialog = (c->dialog_owner_win != None);
      c->dialog_owner_idx = -1;
      get_window_thumbnail(c);
    }
    XFree(data);
  } else {
    Window rroot, parent, *kids;
    unsigned int nkids;
    if (XQueryTree(dpy, root, &rroot, &parent, &kids, &nkids)) {
      for (unsigned int i = 0; i < nkids && nclients < MAX_CLIENTS; i++) {
        XWindowAttributes wa;
        if (!XGetWindowAttributes(dpy, kids[i], &wa))
          continue;
        if (wa.override_redirect)
          continue;
        Client *c = &clients[nclients++];
        c->win = kids[i];
        snprintf(c->title, sizeof(c->title), "%s", get_window_title(kids[i]));
        c->desktop = get_window_desktop(kids[i]);
        Window child;
        int rx, ry;

        if (XTranslateCoordinates(dpy, c->win, root, 0, 0, &rx, &ry, &child)) {

          c->real_x = rx;
          c->real_y = ry;

        } else {

          c->real_x = wa.x;
          c->real_y = wa.y;
        }

        c->real_w = wa.width;
        c->real_h = wa.height;

        c->icon = get_window_icon(kids[i]);

        c->dialog_owner_win = get_dialog_owner(kids[i]);
        c->is_dialog = (c->dialog_owner_win != None);
        c->dialog_owner_idx = -1;

        get_window_thumbnail(c);
      }
      if (kids)
        XFree(kids);
    }
  }

  unsigned long dn;
  long num_desktops = 0;
  unsigned char *nd =
      get_prop(root, A_NET_NUMBER_OF_DESKTOPS, XA_CARDINAL, &dn);
  have_desktops = (nd != NULL);
  if (nd) {
    num_desktops = *(long *)nd;
    XFree(nd);
  }

  unsigned char *cd = get_prop(root, A_NET_CURRENT_DESKTOP, XA_CARDINAL, &dn);
  if (cd) {
    current_desktop = *(long *)cd;
    XFree(cd);
  }

  active_window = None;
  unsigned char *aw = get_prop(root, A_NET_ACTIVE_WINDOW, XA_WINDOW, &dn);
  if (aw) {
    active_window = *(Window *)aw;
    XFree(aw);
  }

  load_desktop_names();

  ngroups = 0;
  if (have_desktops && num_desktops > 0) {
    if (num_desktops > MAX_DESKTOPS)
      num_desktops = MAX_DESKTOPS;
    for (long d = 0; d < num_desktops; d++) {
      int gi = ngroups++;
      groups[gi].id = d;
      groups[gi].has_apps = 0;
      if (d < ndesktop_names && desktop_names[d][0])
        snprintf(groups[gi].name, sizeof(groups[gi].name), "%.127s",
                 desktop_names[d]);
      else
        snprintf(groups[gi].name, sizeof(groups[gi].name), "Desktop %ld",
                 d + 1);
    }

    int kept = 0;
    for (int i = 0; i < nclients; i++) {
      long d = clients[i].desktop;
      int known = (d >= 0 && d < num_desktops);
      if (!known) {
        free_thumbnail(&clients[i]);
        if (clients[i].icon) {
          cairo_surface_destroy(clients[i].icon);
          clients[i].icon = NULL;
        }
        if (have_composite && clients[i].redirected) {
          XCompositeUnredirectWindow(dpy, clients[i].win,
                                     CompositeRedirectAutomatic);
        }
        continue;
      }
      if (kept != i)
        clients[kept] = clients[i];
      kept++;
    }
    nclients = kept;
  } else {
    for (int i = 0; i < nclients; i++) {
      long d = clients[i].desktop;
      int gi = -1;
      for (int g = 0; g < ngroups; g++) {
        if (groups[g].id == d) {
          gi = g;
          break;
        }
      }
      if (gi < 0 && ngroups < MAX_DESKTOPS) {
        gi = ngroups++;
        groups[gi].id = d;
        groups[gi].has_apps = 0;
        if (d < 0)
          snprintf(groups[gi].name, sizeof(groups[gi].name), "Windows");
        else if (d < ndesktop_names && desktop_names[d][0])
          snprintf(groups[gi].name, sizeof(groups[gi].name), "%.127s",
                   desktop_names[d]);
        else
          snprintf(groups[gi].name, sizeof(groups[gi].name), "Desktop %ld",
                   d + 1);
      }
    }
  }
  if (ngroups == 0) {
    groups[0].id = -1;
    groups[0].has_apps = 0;
    snprintf(groups[0].name, sizeof(groups[0].name), "Windows");
    ngroups = 1;
  }

  selected_desktop = current_desktop;
  int found = 0;
  for (int g = 0; g < ngroups; g++) {
    if (groups[g].id == selected_desktop) {
      found = 1;
      break;
    }
  }
  if (!found)
    selected_desktop = groups[0].id;
  for (int i = 0; i < nclients; i++) {
    if (!clients[i].is_dialog)
      continue;
    clients[i].dialog_owner_idx = -1;
    for (int j = 0; j < nclients; j++) {
      if (j == i)
        continue;
      if (clients[j].win == clients[i].dialog_owner_win) {
        clients[i].dialog_owner_idx = j;
        break;
      }
    }
    if (clients[i].dialog_owner_idx < 0)
      clients[i].is_dialog = 0;
  }

  load_snapshots();
  load_stacking_order();
}

// Window ke gird titlebar/border/frame ki real pixels mein extents nikalta
// hai. Pehle mini-box sirf client content (XTranslateCoordinates se) ke rect
// par bana tha, is liye agar WM ne window ko frame/titlebar/border ke andar
// rakha ho to preview mein window right aur top se chhoti ho kar gap deti
// thi (frame wali jagah wallpaper nazar aati thi). Ab frame ko bhi shamil
// karte hain.
static void update_frame_extents(Client *c, int rx, int ry, int rw, int rh,
                                 int client_bw) {
  long l = 0, r = 0, t = 0, b = 0;

  // 1) asal parent frame window (agar WM ne reparent kiya ho)
  Window w = c->win, parent = None, rroot, *kids = NULL;
  unsigned int nk = 0;
  int guard = 0;
  while (guard++ < 8 && XQueryTree(dpy, w, &rroot, &parent, &kids, &nk)) {
    if (kids)
      XFree(kids);
    kids = NULL;
    if (parent == None || parent == root)
      break;
    w = parent;
  }
  int have = 0;
  if (w != c->win) {
    XWindowAttributes fa;
    Window child;
    int fx, fy;
    if (XGetWindowAttributes(dpy, w, &fa) &&
        XTranslateCoordinates(dpy, w, root, 0, 0, &fx, &fy, &child)) {
      long fl = rx - fx + fa.border_width;
      long ft = ry - fy + fa.border_width;
      long fr = (fx + fa.width + fa.border_width) - (rx + rw);
      long fb = (fy + fa.height + fa.border_width) - (ry + rh);
      if (fl >= 0 && ft >= 0 && fr >= 0 && fb >= 0 && fl < 300 && ft < 300 &&
          fr < 300 && fb < 300) {
        l = fl; t = ft; r = fr; b = fb;
        have = 1;
      }
    }
  }

  // 2) _NET_FRAME_EXTENTS (left, right, top, bottom)
  if (!have && A_NET_FRAME_EXTENTS != None) {
    unsigned long n = 0;
    unsigned char *d = get_prop(c->win, A_NET_FRAME_EXTENTS, XA_CARDINAL, &n);
    if (d) {
      if (n >= 4) {
        long *e = (long *)d;
        l = e[0]; r = e[1]; t = e[2]; b = e[3];
      }
      XFree(d);
    }
  }

  // 3) client ka apna X border
  l += client_bw; r += client_bw; t += client_bw; b += client_bw;

  if (l < 0 || l > 300) l = 0;
  if (r < 0 || r > 300) r = 0;
  if (t < 0 || t > 300) t = 0;
  if (b < 0 || b > 300) b = 0;
  c->ext_l = (int)l; c->ext_r = (int)r; c->ext_t = (int)t; c->ext_b = (int)b;
}

// Dock/bar (polybar etc.) ki reserved top/bottom strip nikalta hai
// (_NET_WM_STRUT_PARTIAL / _NET_WM_STRUT). Deskbar boxes sirf is work
// area ko map karte hain, taake bar wali khali strip box mein gap na bane.
static void get_work_area_struts(long *top, long *bottom) {
  *top = 0;
  *bottom = 0;
  Atom a_partial = XInternAtom(dpy, "_NET_WM_STRUT_PARTIAL", False);
  Atom a_strut = XInternAtom(dpy, "_NET_WM_STRUT", False);

  Window r, p, *kids = NULL;
  unsigned int nk = 0;
  if (!XQueryTree(dpy, root, &r, &p, &kids, &nk))
    return;

  for (unsigned int i = 0; i < nk; i++) {
    unsigned long n = 0;
    unsigned char *d = get_prop(kids[i], a_partial, XA_CARDINAL, &n);
    if (!d || n < 4) {
      if (d)
        XFree(d);
      n = 0;
      d = get_prop(kids[i], a_strut, XA_CARDINAL, &n);
    }
    if (!d)
      continue;
    if (n >= 4) {
      long *v = (long *)d; // left, right, top, bottom
      if (v[2] > *top)
        *top = v[2];
      if (v[3] > *bottom)
        *bottom = v[3];
    }
    XFree(d);
  }
  if (kids)
    XFree(kids);

  // WM agar _NET_WORKAREA set karta hai to usme dock (cairo-dock/plank,
  // chahe strut na dein) ki reserved jagah already minus hoti hai.
  {
    Atom a_wa = XInternAtom(dpy, "_NET_WORKAREA", False);
    unsigned long n = 0;
    unsigned char *d = get_prop(root, a_wa, XA_CARDINAL, &n);
    if (d) {
      if (n >= 4) {
        long *v = (long *)d; // x, y, w, h
        long wt = v[1];
        long wb = (long)sh - (v[1] + v[3]);
        if (wt > *top && wt >= 0 && wt <= sh / 4)
          *top = wt;
        if (wb > *bottom && wb >= 0 && wb <= sh / 4)
          *bottom = wb;
      }
      XFree(d);
    }
  }

  if (*top < 0 || *top > sh / 4)
    *top = 0;
  if (*bottom < 0 || *bottom > sh / 4)
    *bottom = 0;
}

// Live desktop ki bari window se seekha hua bottom gap yaad rakhne ke liye
// (file cache). Jab live desktop ki window resize ho jaye to wo "bari
// window" wali shart (>=85% height) poori nahi karti aur reference gum ho
// jata tha — us surat mein baaki (resize na hue) workspaces ke boxes mein
// gap aa jata tha. Ab pichli dafa seekha hua gap file se wapas mil jata hai.
static void gap_cache_path(char *buf, size_t n) {
  snprintf(buf, n, "/tmp/wsoverview_gap3_%u_%dx%d", (unsigned)getuid(), sw,
           sh);
}

static long gap_cache_load(void) {
  char path[256];
  gap_cache_path(path, sizeof path);
  FILE *f = fopen(path, "r");
  if (!f)
    return -1;
  long v = -1;
  if (fscanf(f, "%ld", &v) != 1)
    v = -1;
  fclose(f);
  if (v < 0 || v > sh / 4)
    return -1;
  return v;
}

static void gap_cache_save(long v) {
  char path[256];
  gap_cache_path(path, sizeof path);
  FILE *f = fopen(path, "w");
  if (!f)
    return;
  fprintf(f, "%ld\n", v);
  fclose(f);
}

static void layout_desktop_bar(void) {
  /*
   * WM slide/workspace switching can move windows between their real screen
   * positions and their parked/off-screen positions without changing the
   * client list.  Keep real_x/real_y/real_w/real_h current before calculating
   * any desktop thumbnail.  In particular this prevents a popup/dialog on an
   * inactive workspace from being drawn at a stale position.
   */
  update_minimized_flags();
  for (int i = 0; i < nclients; i++) {
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, clients[i].win, &wa))
      continue;

    Window child;
    int rx, ry;
    if (XTranslateCoordinates(dpy, clients[i].win, root, 0, 0, &rx, &ry,
                              &child)) {
      clients[i].real_x = rx;
      clients[i].real_y = ry;
    } else {
      clients[i].real_x = wa.x;
      clients[i].real_y = wa.y;
    }
    clients[i].real_w = wa.width;
    clients[i].real_h = wa.height;
    update_frame_extents(&clients[i], clients[i].real_x, clients[i].real_y,
                         wa.width, wa.height, wa.border_width);
    if (debug_enabled)
      fprintf(stderr, "[wsoverview] frame ext win=0x%lx l=%d r=%d t=%d b=%d\n",
              (unsigned long)clients[i].win, clients[i].ext_l, clients[i].ext_r,
              clients[i].ext_t, clients[i].ext_b);
  }

  /*
   * Live (current) desktop ki bari windows se bottom margin seekho — wahan
   * coordinates asal hote hain (bar/gap/border sab shamil). Inactive
   * (parked) workspaces ki windows ko isi margin par bottom se anchor karte
   * hain, taake un ke boxes mein bottom gap current wale jaisa hi rahe.
   */
  // Polybar (top/bottom ya dono) ki reserved strip pehle nikalo — live gap
  // ka reference isi ke hisaab se lete hain.
  long work_top = 0, work_bot = 0;
  get_work_area_struts(&work_top, &work_bot);
  long work_h = (long)sh - work_top - work_bot;
  if (work_h < sh / 2) {
    work_top = 0;
    work_bot = 0;
    work_h = sh;
  }

  int have_live_ref = 0;
  long live_gap_b = 0; // bottom bar + extra gap (screen bottom se)
  {
    // Sirf "extra" gap (window ka bar ke baad wala margin: tiling gap,
    // border waghera) track aur cache karte hain. Bar ki height alag se
    // har dafa strut se aati hai — is liye bar add/remove/resize karne
    // par purana cache galat bottom gap nahi deta (pehle top+bottom dono
    // polybar lagane par parked boxes mein gap aa jata tha).
    long extra = -1;
    long best_oh = 0;
    for (int i = 0; i < nclients; i++) {
      Client *c = &clients[i];
      if (!have_desktops || c->desktop != current_desktop || c->is_dialog ||
          c->real_w <= 0 || c->real_h <= 0)
        continue;
      long oh = (long)c->real_h + c->ext_t + c->ext_b;
      if (oh * 100 < work_h * 85)
        continue;
      long gb = (long)sh - ((long)c->real_y + c->real_h + c->ext_b);
      if (gb < 0 || gb > sh / 3)
        continue;
      long ex = gb - work_bot;
      if (ex < 0)
        ex = 0;
      // Reference = live desktop ki SAB SE BARI (maximized/tiled) window.
      // Pehle yahan "sab se chhota gap" + purani cache ka min liya jata
      // tha, jis se dock/bar badalne (e.g. cairo-dock jo apps ko neeche
      // se gap deta hai) ke baad purana chhota gap atak jata tha aur
      // doosre workspaces ke boxes mein apps neeche khisak kar upar gap
      // dikhate thay. Ab hamesha LIVE asal position se seekhte hain.
      if (oh > best_oh || (oh == best_oh && ex < extra)) {
        best_oh = oh;
        extra = ex;
      }
    }

    long cached = gap_cache_load();
    if (extra >= 0) {
      // Live window lagbhag poora work area bhar rahi ho (maximized/tiled)
      // to ye asal gap hai: cache ko OVERWRITE karo. Warna (sab live
      // windows resize hui hui hain) pichla bharosemand cache use karo.
      if (best_oh * 100 >= work_h * 92 || cached < 0) {
        if (cached != extra)
          gap_cache_save(extra);
      } else {
        extra = cached;
      }
    } else if (cached >= 0) {
      extra = cached;
    }
    if (extra >= 0) {
      live_gap_b = work_bot + extra;
      have_live_ref = 1;
    }
  }

  if (debug_enabled)
    fprintf(stderr,
            "[wsoverview] REF have_live_ref=%d live_gap_b=%ld work_top=%ld "
            "work_bot=%ld work_h=%ld sh=%d cur_desktop=%ld\n",
            have_live_ref, live_gap_b, work_top, work_bot, work_h, sh,
            current_desktop);

  int n = (ngroups > 0 ? ngroups : 1) + 1; // +1 = "+" tile (KDE jesa)
  double aspect = (double)sw / (double)sh;
  int box_h = DESKBAR_H;
  int box_w = (int)(box_h * aspect + 0.2);

  int total_w = n * box_w + (n + 1) * DESKBOX_PAD;
  if (total_w > sw) {
    double scale = (double)(sw - (n + 1) * DESKBOX_PAD) / (double)(n * box_w);
    if (scale < 0.05)
      scale = 0.05;
    box_h = (int)(box_h * scale + 0.5);
    box_w = (int)(box_w * scale + 0.5);
  }
  if (box_h < 40)
    box_h = 40;
  if (box_w < 60)
    box_w = 60;
  deskbar_box_h = box_h;
  // Boxes screen ke TOP par: upar DESKBAR_Y margin, box ke neeche naam wali
  // patti (DESKLABEL_H) — uske neeche main panel shuru hota hai.
  deskbar_y = DESKBAR_Y;

  total_w = n * box_w + (n - 1) * DESKBOX_PAD;
  int gx = (sw - total_w) / 2;
  if (gx < DESKBOX_PAD)
    gx = DESKBOX_PAD;

  for (int i = 0; i < nclients; i++) {
    clients[i].mini_w = 0;
    clients[i].mini_h = 0;
    clients[i].cmini_w = 0;
    clients[i].cmini_h = 0;
  }

  for (int g = 0; g < ngroups; g++) {
    groups[g].x = gx;
    groups[g].y = deskbar_y;
    groups[g].w = box_w;
    groups[g].h = box_h;
    gx += box_w + DESKBOX_PAD;

    int count = 0;

    for (int i = 0; i < nclients; i++) {
      if (clients[i].desktop == groups[g].id)
        count++;
    }

    groups[g].has_apps = (count > 0);

    if (count == 0)
      continue;

    int inner_x = groups[g].x + MINI_PAD;
    int inner_y = groups[g].y + MINI_PAD;

    int inner_w = groups[g].w - MINI_PAD * 2;
    int inner_h = groups[g].h - MINI_PAD * 2;

    if (inner_w < 1)
      inner_w = 1;

    if (inner_h < 1)
      inner_h = 1;

    long bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    int have_bbox = 0;
    for (int i = 0; i < nclients; i++) {
      Client *c = &clients[i];
      if (c->desktop != groups[g].id || c->real_w <= 0 || c->real_h <= 0 ||
          mini_hidden[i])
        continue;
      if (!have_bbox) {
        bx0 = c->real_x;
        by0 = c->real_y;
        bx1 = c->real_x + c->real_w;
        by1 = c->real_y + c->real_h;
        have_bbox = 1;
      } else {
        if (c->real_x < bx0)
          bx0 = c->real_x;
        if (c->real_y < by0)
          by0 = c->real_y;
        if (c->real_x + c->real_w > bx1)
          bx1 = c->real_x + c->real_w;
        if (c->real_y + c->real_h > by1)
          by1 = c->real_y + c->real_h;
      }
    }

    long origin_x = 0, origin_y = 0;
    long span_w = sw, span_h = sh;
    if (have_desktops && groups[g].id == current_desktop) {
      origin_x = 0;
      origin_y = 0;
      span_w = sw;
      span_h = sh;
    } else if (have_desktops) {
      origin_x = (long)sw * (groups[g].id + 2);
      origin_y = 0;
      span_w = sw;
      span_h = sh;
    } else if (have_bbox && (bx0 < 0 || by0 < 0 || bx1 > sw || by1 > sh)) {
      origin_x = bx0;
      origin_y = by0;
      span_w = bx1 - bx0;
      span_h = by1 - by0;
      if (span_w < 1)
        span_w = 1;
      if (span_h < 1)
        span_h = 1;
    }

    if (debug_enabled) {
      fprintf(stderr,
              "[wsoverview] desktop=%ld (%s) bbox=(%ld,%ld)-(%ld,%ld) "
              "screen=%dx%d -> origin=(%ld,%ld) span=%ldx%ld %s\n",
              groups[g].id, groups[g].name, bx0, by0, bx1, by1, sw, sh,
              origin_x, origin_y, span_w, span_h,
              (origin_x != 0 || origin_y != 0 || span_w != sw || span_h != sh)
                  ? "[OFF-SCREEN MODE]"
                  : "[NORMAL SCREEN MODE]");
      for (int i = 0; i < nclients; i++) {
        Client *c = &clients[i];
        if (c->desktop != groups[g].id)
          continue;
        fprintf(stderr,
                "[wsoverview]   client win=0x%lx title=\"%s\" "
                "x=%d y=%d w=%d h=%d min=%d view=%d snap=%d(%d,%d %dx%d z=%d)"
                " dlg=%d\n",
                (unsigned long)c->win, c->title, c->real_x, c->real_y,
                c->real_w, c->real_h, c->minimized, c->viewable,
                c->snap_valid, c->snap_x, c->snap_y, c->snap_w, c->snap_h,
                c->snap_z, c->is_dialog);
      }
    }

    // Pehle yahan sirf uniform scale (aspect-preserve) use hota tha, jis
    // se agar box ka available inner area (MINI_TITLE_H/padding ki wajah
    // se) screen ke asal aspect ratio se thora mismatch hota, to preview
    // chhota reh jata aur left-right (ya top-bottom) khali gap aa jata
    // tha. Ab wallpaper preview ki tarah alag X/Y scale use kar ke box
    // ko poora fill kiya jata hai (auto-fit, koi gap nahi).
    double scale_x = (double)inner_w / (double)span_w;
    // Desktop-mode mein sirf work area (screen minus polybar strut) map
    // hota hai, is liye bar wali top strip box mein gap nahi banti.
    long map_top = have_desktops ? work_top : 0;
    double scale_y =
        (double)inner_h / (double)(have_desktops ? work_h : span_h);

    int preview_x = inner_x;
    int preview_y = inner_y;

    for (int i = 0; i < nclients; i++) {

      Client *c = &clients[i];

      if (c->desktop != groups[g].id)
        continue;

      if (c->real_w <= 0 || c->real_h <= 0)
        continue;

      if (mini_hidden[i])
        continue;

      // Pehle yahan dialogs (copy popup waghera) ke liye alag "budget"
      // based chhoti size force ki jati thi (owner box ka 60%, apna
      // alag dscale), lekin position (mini_x/mini_y) still asal
      // real_x/real_y se hi calculate hoti thi. Is wajah se dialog ka
      // size real proportion se match nahi karta tha, jis se box apni
      // asal (overview se pehle wali) jagah se thora shift/misaligned
      // dikhta tha. Ab dialogs bhi baaki normal windows ki tarah hi
      // sirf real_x/real_y aur scale_x/scale_y se calculate hote hain,
      // taake unki position+size hubahu wahi ho jo overview khulne se
      // pehle thi.
      int reel_mode = (groups[g].id >= 0 && groups[g].id < MAX_DESKTOPS &&
                       workspace_mode[groups[g].id] == 0);

      /*
       * SLIDE/REEL POSITION FIX
       *
       * Inactive slide workspaces mein WM window ko parked coordinate par
       * rakhta hai.  Parked X ko seedha preview mein map karna resized
       * windows ke liye reliable nahi hai: resize ke baad WM ka parked X
       * window ke current width/slot ke saath change ho sakta hai, jis se
       * thumbnail left edge par chala jata hai.
       *
       * The workspace itself is always one screen wide.  For an inactive
       * reel desktop, derive the preview position from the window's
       * workspace-local offset after removing the desktop parking origin.
       *
       * Keep the local X/Y offset, but clamp it to the actual workspace
       * bounds.  Do NOT center the window merely because the workspace is
       * inactive.  This makes a resized window keep the same relative
       * position it had on its real workspace.
       */
      long local_x = (long)c->real_x - origin_x;
      long local_y = (long)c->real_y - origin_y;

      // Ye "fit inside workspace" clamp SIRF inactive/parked reel
      // desktops ke liye chalni chahiye (jahan real_x/real_y ek parked
      // band-offset hai, real on-screen position nahi - dekhein upar
      // wala comment). Live/current desktop (ya tiling/floating mode)
      // ki windows ke real_x/real_y hamesha asal on-screen coordinates
      // hote hain, isliye wahan clamp NAHI lagani chahiye - warna agar
      // user window ko jaan-boojh kar screen se bahar (off-screen)
      // drag kare (jaise left/bottom edge se bahar), to preview use
      // galat tarah se poora box ke andar "fit" dikha deta hai, jabke
      // real screen par window clipped/cut-off hoti hai. Pehle yahan
      // reel_mode compute hota tha lekin is check mein use hi nahi
      // hota tha - isi wajah se ye bug current/live workspace par bhi
      // (jahan clamp bilkul zaroori nahi thi) laag ho raha tha.
      int is_live_group = (groups[g].id == current_desktop);
      if (reel_mode && !is_live_group) {
        /*
         * EXACT POSITION (real stack jesa)
         *
         * WM ab parked windows ko asal (unclamped) X/Y par park karta hai
         * (origin + workspace_win_x/y), aur log se bhi confirm hai ke
         * parked coordinates bilkul sahi hote hain. Is liye local_x/local_y
         * ko ab hubahu real_x/real_y se nikala jata hai — koi tolerance,
         * koi "poori window andar clamp", koi 85% wali centering ya bottom
         * anchor NAHI: in sab ki wajah se thora sa bhi dhakelne par preview
         * real position se hat jata tha.
         *
         * Sirf ek safety clamp: window ka kam az kam thora sa hissa (vis)
         * workspace mein rahe, warna kisi garbage parked coordinate se window
         * box se poori gayab ho jati. Box ka clip bahar wala hissa kaat deta
         * hai.
         */
        /*
         * NO pull-back clamp: pehle yahan har parked window ka kam az kam
         * sw/8 x sh/8 hissa zabardasti workspace ke andar kheench liya jata
         * tha, is wajah se jo window real screen se bahar slide ho chuki
         * thi wo bhi inactive workspace ke box mein kinare par nazar aati
         * thi (aur doosri apps ke upar/neeche overlap hoti thi). Ab position
         * bilkul asal rehti hai; box ka clip off-screen hissa khud kaat
         * deta hai. Sirf overflow se bachne ke liye bohat door ki window ko
         * "door hi" rakha jata hai (phir bhi screen se bahar).
         */
        // Asal (workspace chhodte waqt ki) position snapshot se, agar hai.
        if (c->snap_valid) {
          local_x = c->snap_x;
          local_y = c->snap_y;
        }
        long far_x = (long)sw + (long)c->real_w;
        long far_y = (long)sh + (long)c->real_h;
        if (local_x < -far_x)
          local_x = -far_x;
        if (local_x > 2L * sw)
          local_x = 2L * sw;
        if (local_y < -far_y)
          local_y = -far_y;
        if (local_y > 2L * sh)
          local_y = 2L * sh;

        if (debug_enabled)
          fprintf(stderr,
                  "[wsoverview] parked desk=%ld win=0x%lx real=(%d,%d) "
                  "origin_x=%ld -> local=(%ld,%ld) size=%dx%d\n",
                  groups[g].id, (unsigned long)c->win, c->real_x, c->real_y,
                  origin_x, local_x, local_y, c->real_w, c->real_h);
      }

      /*
       * Pehle yahan mini_x/mini_w alag alag (int) truncate hote thay:
       * left edge neeche aur width neeche round hoti thi, is liye window
       * ka right edge 1-2px andar reh jata tha aur box ke right side par
       * gap aa jata tha (windows right se thori left lagti thin). Ab
       * left/right aur top/bottom EDGES ko alag alag nearest pixel par
       * round karte hain (width = right_edge - left_edge), aur agar koi
       * edge box ki kinaray ke 2px ke andar ho to usay exactly kinaray par
       * snap kar dete hain.
       */
      // Client content ke edges
      long ly = local_y - map_top;
      double cx0 = preview_x + (double)local_x * scale_x;
      double cy0 = preview_y + (double)ly * scale_y;
      double cx1 = preview_x + (double)(local_x + c->real_w) * scale_x;
      double cy1 = preview_y + (double)(ly + c->real_h) * scale_y;
      // OUTER (frame/titlebar/border samet) edges
      double fx0 = preview_x + (double)(local_x - c->ext_l) * scale_x;
      double fy0 = preview_y + (double)(ly - c->ext_t) * scale_y;
      double fx1 = preview_x + (double)(local_x + c->real_w + c->ext_r) * scale_x;
      double fy1 = preview_y + (double)(ly + c->real_h + c->ext_b) * scale_y;
      // NOTE: yahan pehle cy0/fy0/cy1/fy1 ko box ke ytop/ybot par clamp kiya
      // jata tha. Thumbnail rect (cmini) ke hisaab se scale hota hai, is liye
      // top/bottom se bahar dhakeli hui window cut-off hone ki jagah
      // PICHKAY (squash) ho jati thi. Ab rect ko asal jagah par rehne dete
      // hain; draw() ka box-clip bahar wala hissa kaat deta hai.

      // 14 real px = WM gap (10) + border (3) + 1; box scale ke hisaab se
      const double snap_x = 14.0 * scale_x + 0.5;
      const double snap_y = 14.0 * scale_y + 0.5;
      double bx0_ = inner_x, by0_ = inner_y;
      double bx1_ = inner_x + inner_w, by1_ = inner_y + inner_h;
      if (fabs(fx0 - bx0_) < snap_x) fx0 = bx0_;
      if (fabs(fy0 - by0_) < snap_y) fy0 = by0_;
      if (fabs(fx1 - bx1_) < snap_x) fx1 = bx1_;
      if (fabs(fy1 - by1_) < snap_y) fy1 = by1_;
      if (fabs(cx0 - bx0_) < snap_x) cx0 = bx0_;
      if (fabs(cy0 - by0_) < snap_y) cy0 = by0_;
      if (fabs(cx1 - bx1_) < snap_x) cx1 = bx1_;
      if (fabs(cy1 - by1_) < snap_y) cy1 = by1_;

      c->mini_x = (int)floor(fx0 + 0.5);
      c->mini_y = (int)floor(fy0 + 0.5);
      c->mini_w = (int)floor(fx1 + 0.5) - c->mini_x;
      c->mini_h = (int)floor(fy1 + 0.5) - c->mini_y;
      c->cmini_x = (int)floor(cx0 + 0.5);
      c->cmini_y = (int)floor(cy0 + 0.5);
      c->cmini_w = (int)floor(cx1 + 0.5) - c->cmini_x;
      c->cmini_h = (int)floor(cy1 + 0.5) - c->cmini_y;

      if (c->cmini_w < 2) c->cmini_w = 2;
      if (c->cmini_h < 2) c->cmini_h = 2;
      if (c->mini_w < 2)
        c->mini_w = 2;

      if (c->mini_h < 2)
        c->mini_h = 2;
    }
  }
}

// Main window-grid wala rounded "panel" (KDE overview ka wallpaper wala
// bara rectangle). Deskbar + label + search ke neeche, sides par margin.
static void panel_rect(int *x, int *y, int *w, int *h) {
  *x = (int)(sw * 0.068);
  // Boxes ab upar hain: panel unke aur naam wali patti ke neeche shuru hota
  // hai aur screen ke bottom (PANEL_BOTTOM margin) tak jata hai.
  *y = deskbar_y + deskbar_box_h + DESKLABEL_H + 16;
  *w = sw - *x * 2;
  *h = sh - PANEL_BOTTOM - *y;
  if (*w < 1) *w = 1;
  if (*h < 1) *h = 1;
}

// Cards ko order barqarar rakhte hue rows mein baantta hai: har row ki
// width limit se zyada na ho. row_start[] bharta hai, rows ki tadaad deta hai.
static int pack_rows(const double *nat_w, int count, double scale, double gap,
                     double limit, int *row_start) {
  int nrows = 0;
  double row_w = 0;
  row_start[0] = 0;
  for (int k = 0; k < count; k++) {
    double w = nat_w[k] * scale;
    if (k == row_start[nrows]) {
      row_w = w;
    } else if (row_w + gap + w <= limit) {
      row_w += gap + w;
    } else {
      nrows++;
      row_start[nrows] = k;
      row_w = w;
    }
  }
  nrows++;
  row_start[nrows] = count;
  return nrows;
}

static void layout_main_grid(void) {
  int pnx, pny, pnw, pnh;
  panel_rect(&pnx, &pny, &pnw, &pnh);
  int area_x = pnx + PANEL_INNER_PAD;
  int area_y = pny + PANEL_INNER_PAD;
  int area_w = pnw - PANEL_INNER_PAD * 2;
  int area_h = pnh - PANEL_INNER_PAD * 2;
  // Cards ke darmiyan gap screen ki width ke hisaab se (chhoti screen par tight,
  // badi par khula).
  double gap = area_w / 55.0;
  if (gap < 18) gap = 18;
  if (gap > gap + 8) gap = gap + 8;
  if (area_w < 1)
    area_w = 1;
  if (area_h < 1)
    area_h = 1;

  int idxs[MAX_CLIENTS];
  int count = 0;
  for (int i = 0; i < nclients; i++) {
    if (clients[i].desktop == selected_desktop)
      idxs[count++] = i;
    else {
      clients[i].w = 0;
      clients[i].h = 0;
    }
  }
  if (count == 0) {
    focused_client_idx = -1;
    return;
  }

  double nat_w[MAX_CLIENTS], nat_h[MAX_CLIENTS];
  for (int k = 0; k < count; k++) {
    Client *c = &clients[idxs[k]];
    if (c->real_w > 0 && c->real_h > 0) {
      nat_w[k] = c->real_w;
      nat_h[k] = c->real_h;
    } else {
      nat_w[k] = MAIN_CARD_W;
      nat_h[k] = MAIN_CARD_H;
    }
  }

  // *** FIX FOR SINGLE WINDOW ***
  if (count == 1) {
    Client *c = &clients[idxs[0]];

    // Window ki natural aspect ratio maintain karein
    double aspect_ratio = (double)nat_w[0] / nat_h[0];

    // 70% area tak, lekin natural size se 1.5x se zyada upscale nahi (warna
    // blurry lagti hai).
    double max_w = area_w * 0.70;
    double max_h = area_h * 0.70 - LABEL_H;

    double w = max_w;
    double h = w / aspect_ratio;
    if (h > max_h) {
      h = max_h;
      w = h * aspect_ratio;
    }
    if (w > nat_w[0] * 1.5) {
      w = nat_w[0] * 1.5;
      h = w / aspect_ratio;
    }

    // Minimum size limit
    if (w < 100)
      w = 100;
    if (h < 100)
      h = 100;

    // Center position
    c->w = (int)w;
    c->h = (int)h + LABEL_H;
    c->x = area_x + (area_w - c->w) / 2;
    c->y = area_y + (area_h - c->h) / 2;

    focused_client_idx = idxs[0];
    return;
  }
  // *** END FIX ***

  double lo = 0.02, hi = 4.0;
  for (int iter = 0; iter < 40; iter++) {
    double s = (lo + hi) / 2.0;
    double row_w = 0, row_h = 0, total_h = 0;
    int started = 0;
    for (int k = 0; k < count; k++) {
      double w = nat_w[k] * s, h = nat_h[k] * s + LABEL_H;
      if (!started) {
        row_w = w;
        row_h = h;
        started = 1;
      } else if (row_w + gap + w <= area_w) {
        row_w += gap + w;
        if (h > row_h)
          row_h = h;
      } else {
        total_h += row_h + gap;
        row_w = w;
        row_h = h;
      }
    }
    total_h += row_h;
    if (total_h <= area_h)
      lo = s;
    else
      hi = s;
  }

  double scale = lo;
  // Max scale limit
  double max_scale = 1.0; // KDE jesa: natural size se bara nahi
  if (scale > max_scale)
    scale = max_scale;
  if (scale < 0.03)
    scale = 0.03;

  int row_start[MAX_CLIENTS + 1];
  double row_h_arr[MAX_CLIENTS];
  int nrows = 0;
  double grid_h = 0;

  // FIX: pehle rows ko "balance" karne ke baad rows ki composition badal jati
  // thi (jaise ek tall/resized window ab doosri row mein chali jati), jis se
  // total height area_h se barh jati thi aur neeche wali apps panel (box) se
  // bahar nikal jati thin. Ab balance ke baad height check hoti hai: agar fit
  // na ho to unbalanced packing par wapas jate hain, aur phir bhi na ho to
  // scale ko ghata kar dobara try karte hain.
  for (int attempt = 0; attempt < 40; attempt++) {
    nrows = pack_rows(nat_w, count, scale, gap, area_w, row_start);
    int base_start[MAX_CLIENTS + 1];
    int base_rows = nrows;
    for (int i = 0; i <= base_rows; i++)
      base_start[i] = row_start[i];

    // Rows balance karo (rows ki tadaad wahi, minimum width limit dhoondo).
    double lo_w = 0, hi_w = area_w;
    for (int k = 0; k < count; k++)
      if (nat_w[k] * scale > lo_w)
        lo_w = nat_w[k] * scale;
    int tmp_start[MAX_CLIENTS + 1];
    for (int it = 0; it < 30; it++) {
      double mid = (lo_w + hi_w) / 2.0;
      if (pack_rows(nat_w, count, scale, gap, mid, tmp_start) <= base_rows)
        hi_w = mid;
      else
        lo_w = mid;
    }
    nrows = pack_rows(nat_w, count, scale, gap, hi_w, row_start);

    for (int pass = 0; pass < 2; pass++) {
      grid_h = 0;
      for (int r = 0; r < nrows; r++) {
        double rh = 0;
        for (int k = row_start[r]; k < row_start[r + 1]; k++) {
          double h = nat_h[k] * scale + LABEL_H;
          if (h > rh)
            rh = h;
        }
        row_h_arr[r] = rh;
        grid_h += rh;
      }
      grid_h += (nrows - 1) * gap;
      if (grid_h <= area_h || pass == 1)
        break;
      // balanced layout overflow kar rahi hai -> unbalanced par wapas
      nrows = base_rows;
      for (int i = 0; i <= base_rows; i++)
        row_start[i] = base_start[i];
    }

    if (grid_h <= area_h || scale <= 0.02)
      break;
    // abhi bhi fit nahi: scale ghatao aur dobara try karo
    double f = (area_h - (nrows - 1) * gap) / (grid_h - (nrows - 1) * gap);
    if (f > 0.98)
      f = 0.98;
    scale *= f;
  }

  double start_y = area_y + (area_h - grid_h) / 2.0;
  if (start_y < area_y)
    start_y = area_y;

  double cy = start_y;
  for (int r = 0; r < nrows; r++) {
    int first = row_start[r], last = row_start[r + 1];
    double row_w = 0;
    for (int k = first; k < last; k++) {
      row_w += nat_w[k] * scale;
      if (k > first)
        row_w += gap;
    }
    double cx = area_x + (area_w - row_w) / 2.0;
    for (int k = first; k < last; k++) {
      Client *c = &clients[idxs[k]];
      double w = nat_w[k] * scale, h = nat_h[k] * scale + LABEL_H;
      c->x = (int)cx;
      c->y = (int)(cy + (row_h_arr[r] - h) / 2.0);
      c->w = (int)w;
      c->h = (int)h;
      cx += w + gap;
    }
    cy += row_h_arr[r] + gap;
  }

  if (focused_client_idx < 0 || focused_client_idx >= nclients ||
      clients[focused_client_idx].desktop != selected_desktop ||
      clients[focused_client_idx].w <= 0 ||
      clients[focused_client_idx].h <= 0) {
    focused_client_idx = -1;

    // Pehle actual focused window (_NET_ACTIVE_WINDOW) dhoondo — sirf
    // "pehli mili" window mat le lo, warna frame hamesha sab se pehle
    // launch hui app par chala jata hai chahe focus kahin aur ho.
    for (int i = 0; i < nclients; i++) {
      if (clients[i].desktop == selected_desktop && clients[i].w > 0 &&
          clients[i].h > 0 && clients[i].win == active_window) {
        focused_client_idx = i;
        break;
      }
    }

    // active_window is desktop par nahi mili (ya set hi nahi thi) —
    // tabhi fallback k tor par pehli available window le lo.
    if (focused_client_idx < 0) {
      for (int i = 0; i < nclients; i++) {
        if (clients[i].desktop == selected_desktop && clients[i].w > 0 &&
            clients[i].h > 0) {
          focused_client_idx = i;
          break;
        }
      }
    }
  }
}

// Pehle yahan sibling windows ko mini-box se hide kiya jata tha, jis se
// transparent front-app ke peeche wali app gayab ho jati thi. Ab koi window
// force-hide nahi hoti (visibility draw() mein real geometry se nikalti hai),
// is liye sirf flags reset hote hain. Callers ke liye function barqarar hai.
static void detect_slide_hidden(void) {
  // Ab sirf minimized windows hide hoti hain (update_minimized_flags).
  update_minimized_flags();
}

static void layout(void) {
  layout_desktop_bar();
  layout_main_grid();
}

static double ease_out_cubic(double t) {
  double p = t - 1.0;
  return p * p * p + 1.0;
}

// Sine ease-in-out: cubic se naram shuruaat/end, beech mein bhi tez nahi.
static double ease_in_out_sine(double t) {
  return 0.5 - 0.5 * cos(M_PI * t);
}

static double ease_out_quart(double t) {
  double p = 1.0 - t;
  return 1.0 - p * p * p * p;
}

static double ease_in_out_cubic(double t) {
  if (t < 0.5)
    return 4.0 * t * t * t;
  double p = -2.0 * t + 2.0;
  return 1.0 - (p * p * p) / 2.0;
}

// Ek animation ka 0..1 (eased) progress deta hai, elapsed time start_ts se
// naap kar. duration puri ho chuki ho to *active_flag ko khud 0 kar deta
// hai (agla frame se woh animation skip ho jaye).
static double anim_progress(struct timespec *start_ts, double duration_ms,
                            int *active_flag, double (*ease)(double)) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  double elapsed_ms = (now.tv_sec - start_ts->tv_sec) * 1000.0 +
                      (now.tv_nsec - start_ts->tv_nsec) / 1000000.0;
  double t = elapsed_ms / duration_ms;
  if (t >= 1.0) {
    if (active_flag)
      *active_flag = 0;
    return 1.0;
  }
  if (t < 0.0)
    t = 0.0;
  return ease(t);
}

static double get_launch_anim_progress(void) {
  if (!launch_anim_active)
    return 1.0;
  return anim_progress(&launch_anim_start_ts, LAUNCH_ANIM_MS,
                       &launch_anim_active, ease_out_cubic);
}

static double get_grid_anim_progress(void) {
  if (!grid_anim_active)
    return 1.0;
  return anim_progress(&grid_anim_start_ts, GRID_ANIM_MS, &grid_anim_active,
                       ease_in_out_cubic);
}

// ---------------------------------------------------------------------
// Overview OPEN / CLOSE zoom animation (GNOME / KDE jesa).
// Open : p 0 -> 1 (ease-in-out). p=0 par cards apni window ki asal jagah
//        aur asal size par hote hain, p=1 par grid ke card mein.
// Close: p (abhi ki value) -> 0, bilkul ulta zoom-in, phir overview band.
// ---------------------------------------------------------------------
enum { OV_IDLE = 0, OV_OPENING = 1, OV_CLOSING = 2 };
static int ov_phase = OV_IDLE;
static int ov_close_done = 0;
static struct timespec ov_start_ts;
static double ov_last_p = 0.0;
static double ov_close_from = 1.0;

static double ov_clamp01(double v) {
  return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

// Har client ke liye zoom ka source rect (window ki asal screen position)
// freeze karta hai. Sirf wo windows jo abhi real desktop par visible hain.
static void ov_capture_sources(void) {
  for (int i = 0; i < nclients; i++) {
    Client *c = &clients[i];
    c->ov_src_ok = 0;
    if (have_desktops && c->desktop != current_desktop)
      continue;
    if (c->minimized || mini_hidden[i] || c->real_w <= 0 || c->real_h <= 0)
      continue;
    double x0 = c->real_x, y0 = c->real_y;
    Window child;
    int rx, ry;
    if (XTranslateCoordinates(dpy, c->win, root, 0, 0, &rx, &ry, &child)) {
      x0 = rx;
      y0 = ry;
    }
    double x1 = x0 + c->real_w, y1 = y0 + c->real_h;
    double ix0 = x0 < 0 ? 0 : x0, iy0 = y0 < 0 ? 0 : y0;
    double ix1 = x1 > sw ? sw : x1, iy1 = y1 > sh ? sh : y1;
    if (ix1 <= ix0 || iy1 <= iy0)
      continue;
    double vis = (ix1 - ix0) * (iy1 - iy0);
    double area = (double)c->real_w * (double)c->real_h;
    if (vis < area * OV_SRC_MIN_VISIBLE)
      continue;
    c->ov_sx = x0;
    c->ov_sy = y0;
    c->ov_sw = c->real_w;
    c->ov_sh = c->real_h;
    c->ov_src_ok = 1;
  }
}

static void ov_begin_open(void) {
  ov_capture_sources();
  ov_phase = OV_OPENING;
  ov_close_done = 0;
  ov_last_p = 0.0;
  clock_gettime(CLOCK_MONOTONIC, &ov_start_ts);
}

// Overview map hone ke baad clock dobara shuru karo taake pehle frames
// (map ka wait) animation ka waqt na kha jayein.
static void ov_restart_open_clock(void) {
  // Clock yahan start nahi hota: pehla (sab se bhaari) frame draw hone ke baad
  // start hota hai (ov_clock_after_draw), taake us frame ka waqt animation
  // ke shuru ke frames na kha jaye -> shuru mein jhatka / skip nahi.
  if (ov_phase == OV_OPENING)
    ov_clock_arm = 1;
}

static void ov_clock_after_draw(void) {
  if (ov_clock_arm) {
    ov_clock_arm = 0;
    clock_gettime(CLOCK_MONOTONIC, &ov_start_ts);
  }
}

static void ov_begin_close(void) {
  if (ov_phase == OV_CLOSING)
    return;
  ov_clock_arm = 0;
  ov_close_from = (ov_phase == OV_OPENING) ? ov_last_p : 1.0;
  dnd_active = 0;
  dnd_moved = 0;
  dnd_client_idx = -1;
  ov_capture_sources();
  // Live wallpaper aage badh chuka hota hai: close crossfade ka sharp
  // snapshot clock start hone se PEHLE taaza lo (animation ke andar nahi).
  if (xwinwrap_win != None) {
    wp_full_dirty = 1;
    build_wp_full();
  }
  warm_thumb_caches(); // thumbnail snapshot+mips clock se PEHLE
  ov_phase = OV_CLOSING;
  ov_close_done = 0;
  clock_gettime(CLOCK_MONOTONIC, &ov_start_ts);
  need_redraw = 1;
}

// Overall open/close progress (0..1). draw() har frame ek dafa call karta hai.
static double get_ov_progress(void) {
  if (ov_phase == OV_IDLE)
    return 1.0;
  if (ov_phase == OV_OPENING && ov_clock_arm) {
    ov_last_p = 0.0; // pehla frame: abhi animation shuru nahi hui
    return 0.0;
  }
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  double elapsed_ms = (now.tv_sec - ov_start_ts.tv_sec) * 1000.0 +
                      (now.tv_nsec - ov_start_ts.tv_nsec) / 1000000.0;
  double dur = ov_phase == OV_OPENING ? OV_OPEN_MS : OV_CLOSE_MS;
  double t = ov_clamp01(elapsed_ms / dur);
  // Open aur close dono par smooth ease-in-out (sine).
  double e = ease_in_out_sine(t);
  if (ov_phase == OV_OPENING) {
    if (t >= 1.0) {
      ov_phase = OV_IDLE;
      ov_last_p = 1.0;
      return 1.0;
    }
    ov_last_p = e;
    return e;
  }
  // closing
  if (t >= 1.0) {
    ov_close_done = 1;
    ov_last_p = 0.0;
    return 0.0;
  }
  ov_last_p = ov_close_from * (1.0 - e);
  return ov_last_p;
}

// Koi bhi animation (selection slide, grid pop-in, open/close zoom) chal
// rahi ho to true — event loop isay fast (~60fps) pacing ke liye check
// karta hai.
static int any_anim_active(void) {
  return sel_anim_active || grid_anim_active || launch_anim_active ||
         foc_anim_active || ov_phase != OV_IDLE;
}

// Animation ke dauran thumbnails ko RAM snapshot se paint karte hain. Pehle
// har frame har window ka X pixmap server se wapas padha jata tha (GetImage)
// jo animation ko atkata tha. Snapshot ek dafa banta hai, animation khatam
// hote hi hat jata hai (phir live thumbnails wapas).
static void card_thumb_rect(const Client *c, double *x, double *y, double *w,
                            double *h);

static int thumb_cache_build(Client *c) {
  if (!c->thumb_surf || c->real_w <= 0 || c->real_h <= 0)
    return 0;
  if (c->thumb_cache)
    return 1;
  if ((long)c->real_w * (long)c->real_h > 4096L * 2304L)
    return 0;
  cairo_surface_t *s =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, c->real_w, c->real_h);
  if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
    cairo_surface_destroy(s);
    return 0;
  }
  cairo_t *t = cairo_create(s);
  cairo_set_operator(t, CAIRO_OPERATOR_SOURCE);
  cairo_set_source_surface(t, c->thumb_surf, 0, 0);
  cairo_paint(t);
  cairo_destroy(t);
  c->thumb_cache = s;

  // mip chain: final card width tak (exact 2x halving)
  int idx = (int)(c - clients);
  if (idx >= 0 && idx < MAX_CLIENTS) {
    double fx, fy, fw, fh;
    card_thumb_rect(c, &fx, &fy, &fw, &fh);
    cairo_surface_t *prev = s;
    int pw = c->real_w, ph = c->real_h;
    for (int k = 1; k <= THUMB_MIP_MAX; k++) {
      if (fw * (double)(1 << k) > (double)c->real_w)
        break;
      int nw = pw / 2, nh = ph / 2;
      if (nw < 1 || nh < 1)
        break;
      cairo_surface_t *m =
          cairo_image_surface_create(CAIRO_FORMAT_ARGB32, nw, nh);
      if (cairo_surface_status(m) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(m);
        break;
      }
      cairo_t *mc = cairo_create(m);
      cairo_set_operator(mc, CAIRO_OPERATOR_SOURCE);
      cairo_scale(mc, (double)nw / pw, (double)nh / ph);
      cairo_set_source_surface(mc, prev, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(mc), CAIRO_FILTER_BILINEAR);
      cairo_pattern_set_extend(cairo_get_source(mc), CAIRO_EXTEND_PAD);
      cairo_paint(mc);
      cairo_destroy(mc);
      if (thumb_mips[idx][k])
        cairo_surface_destroy(thumb_mips[idx][k]);
      thumb_mips[idx][k] = m;
      prev = m;
      pw = nw;
      ph = nh;
    }
  }
  return 1;
}

static cairo_surface_t *thumb_src(Client *c) {
  if (!c->thumb_surf)
    return NULL;
  if (c->thumb_cache)
    return c->thumb_cache;
  if (!any_anim_active() || c->real_w <= 0 || c->real_h <= 0)
    return c->thumb_surf;
  if (!thumb_cache_build(c))
    return c->thumb_surf;
  return c->thumb_cache;
}

// Card zoom ke liye sahi mip level: tw*2^k <= real_w wala sab se bada k.
static cairo_surface_t *thumb_mip_for(Client *c, double tw, double *rw,
                                      double *rh) {
  int idx = (int)(c - clients);
  if (idx < 0 || idx >= MAX_CLIENTS || !c->thumb_cache || tw < 1.0)
    return NULL;
  int k = 0;
  while (k < THUMB_MIP_MAX && tw * (double)(1 << (k + 1)) <= (double)c->real_w)
    k++;
  while (k > 0 && !thumb_mips[idx][k])
    k--;
  if (k == 0)
    return NULL;
  *rw = cairo_image_surface_get_width(thumb_mips[idx][k]);
  *rh = cairo_image_surface_get_height(thumb_mips[idx][k]);
  return thumb_mips[idx][k];
}

static void warm_thumb_caches(void) {
  for (int i = 0; i < nclients; i++) {
    Client *c = &clients[i];
    if (c->desktop != selected_desktop || c->w <= 0 || c->h <= 0)
      continue;
    thumb_cache_build(c);
  }
}

static void free_thumb_caches(void) {
  for (int i = 0; i < nclients; i++) {
    free_thumb_mips_idx(i);
    if (clients[i].thumb_cache) {
      cairo_surface_destroy(clients[i].thumb_cache);
      clients[i].thumb_cache = NULL;
    }
  }
}

// Focus frame ka abhi ka (animated) rect. *inflight=1 agar slide chal rahi hai.
static void foc_current(double *x, double *y, double *w, double *h,
                        int *inflight) {
  *inflight = 0;
  if (foc_anim_active) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double el = (now.tv_sec - foc_ts.tv_sec) * 1000.0 +
                (now.tv_nsec - foc_ts.tv_nsec) / 1000000.0;
    double t = el / FOC_ANIM_MS;
    if (t < 1.0) {
      double e = ease_out_cubic(t < 0 ? 0 : t);
      *x = foc_fx + (foc_tx - foc_fx) * e;
      *y = foc_fy + (foc_ty - foc_fy) * e;
      *w = foc_fw + (foc_tw - foc_fw) * e;
      *h = foc_fh + (foc_th - foc_fh) * e;
      *inflight = 1;
      return;
    }
    foc_anim_active = 0;
  }
  *x = foc_tx;
  *y = foc_ty;
  *w = foc_tw;
  *h = foc_th;
}

static int find_group_index(long id) {
  for (int g = 0; g < ngroups; g++)
    if (groups[g].id == id)
      return g;
  return -1;
}

// Selection-highlight ka abhi ka animated rectangle nikalta hai — agar
// slide chal rahi ho to from->to ke beech interpolate karta hai, warna
// seedha selected_desktop wali box ka rect deta hai. Animation khatam ho
// chuki ho to yahin sel_anim_active clear kar deta hai.
static int get_selection_anim_rect(double *ox, double *oy, double *ow,
                                   double *oh) {
  int gi = find_group_index(selected_desktop);
  if (gi < 0)
    return 0;
  if (!sel_anim_active) {
    *ox = groups[gi].x;
    *oy = groups[gi].y;
    *ow = groups[gi].w;
    *oh = groups[gi].h;
    return 1;
  }
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  double elapsed_ms = (now.tv_sec - sel_anim_start_ts.tv_sec) * 1000.0 +
                      (now.tv_nsec - sel_anim_start_ts.tv_nsec) / 1000000.0;
  double t = elapsed_ms / SEL_ANIM_MS;
  if (t >= 1.0) {
    sel_anim_active = 0;
    *ox = groups[gi].x;
    *oy = groups[gi].y;
    *ow = groups[gi].w;
    *oh = groups[gi].h;
    return 1;
  }
  double e = ease_out_quart(t);
  *ox = sel_anim_from_x + (sel_anim_to_x - sel_anim_from_x) * e;
  *oy = sel_anim_from_y + (sel_anim_to_y - sel_anim_from_y) * e;
  *ow = sel_anim_from_w + (sel_anim_to_w - sel_anim_from_w) * e;
  *oh = sel_anim_from_h + (sel_anim_to_h - sel_anim_from_h) * e;
  return 1;
}

// selected_desktop ko new_id par change karta hai aur highlight slider ko
// purani box se nayi box ki taraf animate karna shuru karta hai. Ye har
// jagah direct "selected_desktop = X" assignment ki jagah use hota hai
// taake switch hamesha animate ho.
static void set_selected_desktop(long new_id) {
  if (new_id == selected_desktop)
    return;

  double fx, fy, fw, fh;
  if (!get_selection_anim_rect(&fx, &fy, &fw, &fh)) {
    fx = fy = fw = fh = 0;
  }

  selected_desktop = new_id;

  int ngi = find_group_index(selected_desktop);
  if (ngi >= 0) {
    sel_anim_from_x = fx;
    sel_anim_from_y = fy;
    sel_anim_from_w = fw;
    sel_anim_from_h = fh;
    sel_anim_to_x = groups[ngi].x;
    sel_anim_to_y = groups[ngi].y;
    sel_anim_to_w = groups[ngi].w;
    sel_anim_to_h = groups[ngi].h;
    clock_gettime(CLOCK_MONOTONIC, &sel_anim_start_ts);
    sel_anim_active = 1;
    grid_anim_start_ts = sel_anim_start_ts;
    grid_anim_active = 1;
    foc_have = 0;
    foc_anim_active = 0;
  }
}

static int desktop_box_at(int x, int y, int *hit);

static void rounded_rect(cairo_t *c, double x, double y, double w, double h,
                         double r) {
  if (r > w / 2) r = w / 2;
  if (r > h / 2) r = h / 2;
  cairo_new_sub_path(c);
  cairo_arc(c, x + w - r, y + r, r, -M_PI / 2, 0);
  cairo_arc(c, x + w - r, y + h - r, r, 0, M_PI / 2);
  cairo_arc(c, x + r, y + h - r, r, M_PI / 2, M_PI);
  cairo_arc(c, x + r, y + r, r, M_PI, 3 * M_PI / 2);
  cairo_close_path(c);
}

// Text center mein, maxw se lamba ho to UTF-8 safe "..." truncate, halka shadow.
static void draw_text_center(cairo_t *c, const char *txt, double cx,
                             double baseline, double size, double maxw,
                             double alpha, int bold) {
  cairo_save(c);
  cairo_select_font_face(c, "Sans", CAIRO_FONT_SLANT_NORMAL,
                         bold ? CAIRO_FONT_WEIGHT_BOLD
                              : CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(c, size);
  char buf[300], tmp[320];
  snprintf(buf, sizeof buf, "%s", txt ? txt : "");
  snprintf(tmp, sizeof tmp, "%s", buf);
  cairo_text_extents_t e;
  cairo_text_extents(c, tmp, &e);
  size_t len = strlen(buf);
  while (e.x_advance > maxw && len > 0) {
    len--;
    while (len > 0 && (buf[len] & 0xC0) == 0x80)
      len--;
    buf[len] = 0;
    snprintf(tmp, sizeof tmp, "%s...", buf);
    cairo_text_extents(c, tmp, &e);
  }
  double x = cx - e.x_advance / 2.0;
  cairo_set_source_rgba(c, 0, 0, 0, 0.55 * alpha);
  cairo_move_to(c, x + 1, baseline + 1);
  cairo_show_text(c, tmp);
  cairo_set_source_rgba(c, 1, 1, 1, alpha);
  cairo_move_to(c, x, baseline);
  cairo_show_text(c, tmp);
  cairo_restore(c);
}

// Card ke andar asal thumbnail ka rect (neeche LABEL_H title/icon ke liye).
static void card_thumb_rect(const Client *c, double *x, double *y, double *w,
                            double *h) {
  double ax = c->x, ay = c->y;
  double aw = c->w, ah = c->h - LABEL_H;
  if (ah < 4) ah = 4;
  if (c->real_w > 0 && c->real_h > 0) {
    double s = aw / c->real_w;
    double s2 = ah / c->real_h;
    if (s2 < s) s = s2;
    *w = c->real_w * s;
    *h = c->real_h * s;
  } else {
    *w = aw;
    *h = ah;
  }
  *x = ax + (aw - *w) / 2.0;
  *y = ay + (ah - *h) / 2.0;
}

// Wallpaper ko poori screen (sw x sh) par bilkul usi tarah paint karta hai
// jaise real screen par dikhta hai: wallpaper ki asal size se screen size
// tak scale hota hai (na zoom, na crop). Panel aur blurred background dono
// isi coordinate mapping par chalte hain, is liye panel ke andar wallpaper
// blur wale hisse se pixel-to-pixel align rehta hai.
static void paint_wallpaper_rect(cairo_t *c, double x, double y, double w,
                                 double h) {
  if (!wallpaper_surf)
    return;
  // Live wallpaper + panel ka size cache se match: X server se 4K pixmap
  // padhne ke bajaye cached image 1:1 blit (bilkul wahi pixels, bohot sasta).
  if (wp_panel_surf && xwinwrap_win != None && fabs(w - wp_panel_w) < 0.5 &&
      fabs(h - wp_panel_h) < 0.5) {
    cairo_save(c);
    cairo_translate(c, x, y);
    cairo_set_source_surface(c, wp_panel_surf, 0, 0);
    cairo_paint(c);
    cairo_restore(c);
    return;
  }
  int ww = wallpaper_w > 0 ? wallpaper_w : sw;
  int wh = wallpaper_h > 0 ? wallpaper_h : sh;
  cairo_save(c);
  cairo_translate(c, x, y);
  cairo_scale(c, w / ww, h / wh);
  cairo_set_source_surface(c, wallpaper_surf, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_GOOD);
  cairo_paint(c);
  cairo_restore(c);
}

static void paint_wallpaper_screen(cairo_t *c) {
  paint_wallpaper_rect(c, 0, 0, sw, sh);
}

static void build_wp_full(void) {
  if (!wallpaper_surf)
    return;
  if (!wp_full_surf ||
      cairo_image_surface_get_width(wp_full_surf) != sw ||
      cairo_image_surface_get_height(wp_full_surf) != sh) {
    if (wp_full_surf)
      cairo_surface_destroy(wp_full_surf);
    wp_full_surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, sw, sh);
    if (cairo_surface_status(wp_full_surf) != CAIRO_STATUS_SUCCESS) {
      cairo_surface_destroy(wp_full_surf);
      wp_full_surf = NULL;
      return;
    }
  }
  cairo_t *c = cairo_create(wp_full_surf);
  cairo_set_operator(c, CAIRO_OPERATOR_SOURCE);
  paint_wallpaper_screen(c);
  cairo_destroy(c);
  cairo_surface_flush(wp_full_surf);
  wp_full_dirty = 0;
}

static void draw_focus_frame(cairo_t *c, double tx, double ty, double tw,
                             double th, double crad, double ca) {
  for (int gl = 2; gl >= 1; gl--) {
    cairo_set_source_rgba(c, 0.24, 0.56, 0.95, 0.10 * (3 - gl) * ca);
    cairo_set_line_width(c, 3.0 + gl * 4.0);
    rounded_rect(c, tx - 5 + 0.5, ty - 5 + 0.5, tw + 10 - 1, th + 10 - 1,
                 crad + 5);
    cairo_stroke(c);
  }
  cairo_set_source_rgba(c, 0.24, 0.56, 0.95, ca);
  cairo_set_line_width(c, 3.0);
  rounded_rect(c, tx - 5 + 0.5, ty - 5 + 0.5, tw + 10 - 1, th + 10 - 1,
               crad + 5);
  cairo_stroke(c);
}

static void draw(void) {
  struct timespec dbg_t0;
  clock_gettime(CLOCK_MONOTONIC, &dbg_t0);
  /*
   * IMPORTANT: X stacking changes independently of _NET_CLIENT_LIST and can
   * change during workspace switches, focus changes and popup creation.
   * Always take a fresh bottom-to-top snapshot immediately before drawing the
   * mini desktop previews.  The preview renderer below sorts by this rank,
   * so the popup/dialog is painted exactly where it is stacked on the real
   * desktop instead of using stale launch-order information.
   */
  {
    // Animation ke dauran har frame XSync + XQueryTree (round-trip) nahi:
    // 150ms tak purana stacking order kaafi hai.
    static struct timespec last_stack_ts = {0, 0};
    static int last_stack_n = -1;
    struct timespec nst;
    clock_gettime(CLOCK_MONOTONIC, &nst);
    double sel = (nst.tv_sec - last_stack_ts.tv_sec) * 1000.0 +
                 (nst.tv_nsec - last_stack_ts.tv_nsec) / 1000000.0;
    if (!any_anim_active() || last_stack_n != nclients || sel > 150.0) {
      XSync(dpy, False);
      load_stacking_order();
      last_stack_ts = nst;
      last_stack_n = nclients;
    }
  }

  // Open/close animation se pehle (pehla, map se pehle wala frame) heavy
  // caches bana lo, taake animation ke andar koi bhaari X readback na ho.
  if (ov_phase != OV_IDLE && wallpaper_surf) {
    if (wp_full_dirty || !wp_full_surf)
      build_wp_full();
    if (xwinwrap_win != None) {
      int ppx, ppy, ppw, pph;
      panel_rect(&ppx, &ppy, &ppw, &pph);
      if (!wp_panel_surf || wp_panel_w != ppw || wp_panel_h != pph) {
        cairo_surface_flush(wallpaper_surf);
        cairo_surface_mark_dirty(wallpaper_surf);
        build_wallpaper_panel(ppw, pph);
      }
    }
  }

  int launching = launch_anim_active;
  double lp = get_launch_anim_progress();
  double lscale = 0.94 + 0.06 * lp;
  double lalpha = lp;
  // Main grid (windows) aur khali workspace ke panel dono isi ease-in-out
  // progress se animate hote hain.
  double gp = get_grid_anim_progress();
  // Open/close zoom progress (1.0 = overview poori tarah khula).
  double op = get_ov_progress();
  int ov_busy = (ov_phase != OV_IDLE);
  if (launching) {
    cairo_save(bcr);
    cairo_translate(bcr, sw / 2.0, sh / 2.0);
    cairo_scale(bcr, lscale, lscale);
    cairo_translate(bcr, -sw / 2.0, -sh / 2.0);
    cairo_push_group(bcr);
  }

  // 1) poori screen par blurred+dimmed wallpaper (KDE/GNOME overview jesa).
  // Open/close ke dauran asal (sharp) wallpaper se blurred+dim wallpaper
  // mein smooth cross-fade hota hai, taake windows asal desktop se zoom
  // hoti hui lagein.
  if (op < 0.999 && wallpaper_surf && !wso_is_off("fade")) {
    cairo_save(bcr);
    if (wp_full_surf) {
      // frozen RAM snapshot: sasta 1:1 copy, live pixmap readback nahi
      cairo_set_operator(bcr, CAIRO_OPERATOR_SOURCE);
      cairo_set_source_surface(bcr, wp_full_surf, 0, 0);
      cairo_paint(bcr);
    } else {
      paint_wallpaper_screen(bcr);
    }
    cairo_restore(bcr);
    if (wallpaper_blur_surf) {
      cairo_save(bcr);
      cairo_set_source_surface(bcr, wallpaper_blur_surf, 0, 0);
      cairo_paint_with_alpha(bcr, op);
      cairo_restore(bcr);
    } else {
      cairo_set_source_rgba(bcr, 0, 0, 0, 0.55 * op);
      cairo_paint(bcr);
    }
  } else if (wallpaper_blur_surf) {
    cairo_save(bcr);
    cairo_set_source_surface(bcr, wallpaper_blur_surf, 0, 0);
    cairo_paint(bcr);
    cairo_restore(bcr);
  } else if (wallpaper_surf) {
    cairo_save(bcr);
    paint_wallpaper_screen(bcr);
    cairo_set_source_rgba(bcr, 0, 0, 0, 0.55);
    cairo_paint(bcr);
    cairo_restore(bcr);
  } else {
    cairo_set_source_rgba(bcr, 0, 0, 0, 0.85);
    cairo_paint(bcr);
  }

  // 2) beech mein rounded panel: asal (sharp) wallpaper, sides par blur dikhe
  {
    int px, py, pw, ph;
    panel_rect(&px, &py, &pw, &ph);
    // Panel sirf overview open/close par animate hota hai (op). Overview
    // pehle se khula ho aur khali workspace par switch karein to koi
    // animation nahi (gp yahan use nahi hota).
    double panel_t = op;
    int panel_anim = panel_t < 0.999;
    if (panel_anim) {
      double pcx = px + pw / 2.0, pcy = py + ph / 2.0;
      cairo_save(bcr);
      double pscale = wso_is_off("panel") ? 1.0 : 0.92 + 0.08 * panel_t;
      // Scaled panel ke edges integer pixels par snap: sub-pixel edge
      // crawl (halka kapna) nahi.
      double snw = floor(pw * pscale + 0.5), snh = floor(ph * pscale + 0.5);
      double snx = floor(pcx - snw / 2.0 + 0.5), sny = floor(pcy - snh / 2.0 + 0.5);
      cairo_translate(bcr, snx, sny);
      cairo_scale(bcr, snw / pw, snh / ph);
      cairo_translate(bcr, -px, -py);
      // Group sirf panel+shadow ke bounding box jitna: poori screen ka
      // temporary surface har frame allocate/clear/composite nahi hota.
      cairo_rectangle(bcr, px - 14, py - 10, pw + 28, ph + 28);
      cairo_clip(bcr);
      cairo_push_group(bcr);
    }
    for (int s = 3; s >= 1; s--) { // soft shadow
      cairo_set_source_rgba(bcr, 0, 0, 0, 0.10);
      rounded_rect(bcr, px - s * 3, py - s * 2, pw + s * 6, ph + s * 6,
                   PANEL_RADIUS + s * 3);
      cairo_fill(bcr);
    }
    cairo_save(bcr);
    rounded_rect(bcr, px, py, pw, ph, PANEL_RADIUS);
    cairo_clip(bcr);
    if (wallpaper_surf) {
      // Poora wallpaper panel ke andar scale hokar fit (GNOME/KDE jesa),
      // pehle ye 1:1 screen coordinates par paint hota tha is liye sirf
      // beech ka zoomed hissa nazar aata tha.
      paint_wallpaper_rect(bcr, px, py, pw, ph);
      cairo_set_source_rgba(bcr, 0, 0, 0, 0.0);
      cairo_paint(bcr);
    } else {
      cairo_set_source_rgba(bcr, 0.08, 0.08, 0.12, 0.9);
      cairo_paint(bcr);
    }
    cairo_restore(bcr);
    cairo_set_source_rgba(bcr, 1, 1, 1, 0.14);
    cairo_set_line_width(bcr, 1.0);
    rounded_rect(bcr, px + 0.5, py + 0.5, pw - 1, ph - 1, PANEL_RADIUS);
    cairo_stroke(bcr);
    if (panel_anim) {
      cairo_pop_group_to_source(bcr);
      cairo_paint_with_alpha(bcr, panel_t);
      cairo_restore(bcr);
    }
  }

  // Deskbar (desktop boxes) open par upar se halka sa slide+fade hota hai,
  // close par wapas upar chala jata hai.
  int deskbar_anim = op < 0.999;
  if (deskbar_anim) {
    cairo_save(bcr);
    cairo_translate(bcr, 0,
                    wso_is_off("deskbar") ? 0.0
                                           : floor(-(1.0 - op) * 28.0 + 0.5));
    {
      double dy0 = 1e9, dy1 = -1e9;
      for (int g = 0; g < ngroups; g++) {
        if (groups[g].y < dy0)
          dy0 = groups[g].y;
        if (groups[g].y + groups[g].h > dy1)
          dy1 = groups[g].y + groups[g].h;
      }
      if (ngroups > 0) {
        cairo_rectangle(bcr, 0, dy0 - 12, sw, (dy1 - dy0) + 12 + 40);
        cairo_clip(bcr);
      }
    }
    cairo_push_group(bcr);
  }
  for (int g = 0; g < ngroups; g++) {
    Group *grp = &groups[g];
    int selected = grp->id == selected_desktop;

    if (dnd_active && dnd_moved) {
      int hit = 0;
      int hg = desktop_box_at(dnd_cur_x, dnd_cur_y, &hit);
      if (hit && hg == g) {
        cairo_set_source_rgba(bcr, 1.0, 0.85, 0.35, 1.0);
        cairo_set_line_width(bcr, 3.0);
        rounded_rect(bcr, grp->x - 1.5, grp->y - 1.5, grp->w + 3, grp->h + 3,
                     DESKBOX_RADIUS + 2);
        cairo_stroke(bcr);
      }
    }

    // box ke neeche halka shadow
    for (int sh_i = 4; sh_i >= 1; sh_i--) {
      cairo_set_source_rgba(bcr, 0, 0, 0, 0.06);
      rounded_rect(bcr, grp->x - sh_i, grp->y - sh_i + 3, grp->w + sh_i * 2,
                   grp->h + sh_i * 2, DESKBOX_RADIUS + sh_i);
      cairo_fill(bcr);
    }

    // Box ka poora content (wallpaper + mini windows) ek group mein draw hota
    // hai taake opacity ek saath lage (windows aapas mein se na jhalken).
    // Group sirf tab jab opacity sach mein <1 ho. Opacity 1.0 par intermediate
    // group surface se resample/blur ka risk aata hai, is liye seedha draw.
    const double box_alpha =
        selected ? DESKBOX_OPACITY_SELECTED : DESKBOX_OPACITY;
    const int use_group = box_alpha < 0.999;
    if (use_group)
      cairo_push_group(bcr);

    if (wallpaper_thumb_surf) {
      int inner_x = grp->x + MINI_PAD;
      int inner_y = grp->y + MINI_PAD;
      int inner_w = grp->w - MINI_PAD * 2;
      int inner_h = grp->h - MINI_PAD * 2;
      if (inner_w > 0 && inner_h > 0) {
        double sxw = (double)inner_w / (double)wallpaper_thumb_w;
        double syh = (double)inner_h / (double)wallpaper_thumb_h;
        cairo_save(bcr);
        rounded_rect(bcr, inner_x, inner_y, inner_w, inner_h, DESKBOX_RADIUS);
        cairo_clip(bcr);
        cairo_translate(bcr, inner_x, inner_y);
        cairo_scale(bcr, sxw, syh);
        cairo_set_source_surface(bcr, wallpaper_thumb_surf, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(bcr), CAIRO_FILTER_GOOD);
        // cairo_pattern_set_filter(cairo_get_source(bcr),
        //                          CAIRO_FILTER_GOOD);
        cairo_paint(bcr);
        cairo_restore(bcr);
      }
    }

    int mini_clip_x = grp->x + MINI_PAD;
    int mini_clip_y = grp->y + MINI_PAD;
    int mini_clip_w = grp->w - MINI_PAD * 2;
    int mini_clip_h = grp->h - MINI_PAD * 2;
    if (mini_clip_w < 0)
      mini_clip_w = 0;
    if (mini_clip_h < 0)
      mini_clip_h = 0;

    cairo_save(bcr);
    rounded_rect(bcr, mini_clip_x, mini_clip_y, mini_clip_w, mini_clip_h,
                 DESKBOX_RADIUS);
    cairo_clip(bcr);

    // Overlapping (floating) windows pehle sirf array/launch-order mein
    // draw hoti thi, is liye jo app baad mein khuli hoti wahi hamesha
    // upar (on top) nazar aati thi — chahe focus kahin aur switch ho
    // chuka ho. Ab is group ke liye jo window abhi actually focused/
    // last-focused hai usay sab se aakhir mein (yani sab se upar) draw
    // karte hain, taake overview drawing bhi real focus ke mutabiq ho.
    int top_idx = -1;
    for (int i = 0; i < nclients; i++) {
      Client *c = &clients[i];
      if (c->desktop != grp->id || c->mini_w <= 0 || c->mini_h <= 0 ||
          mini_hidden[i])
        continue;
      if (c->win == active_window) {
        top_idx = i;
        break;
      }
    }
    if (top_idx < 0 && grp->id >= 0 && grp->id < MAX_DESKTOPS) {
      Window remembered = last_focused[grp->id];
      if (remembered != None) {
        for (int i = 0; i < nclients; i++) {
          Client *c = &clients[i];
          if (c->desktop != grp->id || c->mini_w <= 0 || c->mini_h <= 0 ||
              mini_hidden[i])
            continue;
          if (c->win == remembered) {
            top_idx = i;
            break;
          }
        }
      }
      if (debug_enabled)
        fprintf(stderr,
                "[wsoverview] group desk=%ld remembered=0x%lx -> top_idx=%d\n",
                grp->id, (unsigned long)remembered, top_idx);
    }

    // Agar jo window "focused/last-focused" nikli wo khud ek dialog hai
    // (polkit, file-chooser, copy-popup waghera - jab wo khuli ho to
    // active_window WM ki taraf se usi par set hota hai), to top_idx ko
    // uski OWNER app par redirect kar do. Warna neeche wala reel-mode
    // single-slide filter sirf dialog ko draw karta aur asli app (jiske
    // uper ye dialog khuli hai) ko top box se poori tarah gayab kar deta
    // - "popup ke peeche app show nahi hoti" wala bug isi se aata tha.
    if (top_idx >= 0 && clients[top_idx].is_dialog &&
        clients[top_idx].dialog_owner_idx >= 0) {
      top_idx = clients[top_idx].dialog_owner_idx;
    }

    // Reel/slide mode workspaces (tiling na floating) mein sirf ek
    // window "asal mein dikhti" hai screen par - baaki reel ki windows
    // off-screen parked hoti hain. Isliye yahan bhi sirf focused/
    // last-focused (top_idx) window dikhao, baaki group ke windows
    // skip kar do. Tiling aur floating mode (aur unknown/-1, purane
    // wm.c ke sath backward-compat ke liye) untouched rehte hain -
    // wahan jaisa pehle tha waisa hi sab windows dikhte hain.
    int reel_mode = (grp->id >= 0 && grp->id < MAX_DESKTOPS &&
                     workspace_mode[grp->id] == 0);

    // PEHLE yahan do passes chalte thay: pehle pass mein sab non-dialog
    // windows apne _NET_CLIENT_LIST (launch/mapping) order mein draw hote
    // thay, phir dusre pass mein HAR dialog zabardasti sab se aakhir (sab
    // ke upar) draw kiya jata tha — chahe real screen par woh dialog us
    // "teesri" (unrelated) app ke NEECHE hi kyun na ho. Isi wajah se agar
    // koi popup (file-manager ka copy-dialog waghera) ghaseet kar kisi
    // teesri app ke upar rakha jata, to us teesri app ka mini-box hissa
    // force-overwrite ho jata tha, aur floating mode mein beech wali app
    // popup+owner ke darmiyan chhup jati thi — kyunke draw order REAL
    // on-screen stacking (Z-order) follow nahi karta tha, sirf "dialog
    // hamesha upar" wala hardcoded rule follow karta tha.
    //
    // Ab sirf ek pass mein, is group ke visible clients ko unke REAL
    // stacking rank (client_stack_rank, XQueryTree se — load_stacking_order
    // dekhein) ke mutabiq sort karke bottom-to-top draw karte hain. Isi se
    // mini-box bilkul wahi dikhata hai jo real screen par actually stacked
    // hai — koi bhi window force-on-top ya force-hide nahi hoti.
    int draw_order[MAX_CLIENTS];
    int ndraw = 0;

    /*
     * Reel/slide mode normally shows only the current slide.  A dialog is
     * different: it can be dragged away from its owner and placed over any
     * other app.  In that case the deskbar thumbnail must contain the actual
     * visible stack: the current app, the dialog, and the app physically
     * underneath that dialog — aur sirf WOHI app, koi aur nahi.
     *
     * IMPORTANT FIX: real_x/real_y/real_w/real_h ka rect-overlap test SIRF
     * us group ke liye meaningful hai jo abhi actually current_desktop hai —
     * kyunke sirf usi ki windows real screen par wahin hoti hain jahan
     * unke reported coordinates kehte hain. Baaki (background/inactive)
     * reel workspaces ki windows sirf off-screen "parked" hoti hain (dekhein
     * switch_workspace() mein local_offset logic) — wahan real_x sirf ek
     * collision-avoidance band-offset hai, real visual stacking nahi. Agar
     * wahan bhi ye overlap-test chalaya jaye to, chunke reel ki har window
     * taqreeban poori screen-width ki hoti hai aur sirf thore se slot_w
     * offset par park hoti hai, EK dialog ka parked rect us group ki
     * KAI (ya sab) non-focused parked windows se overlap kar jata hai —
     * nateeja: background workspaces ke mini-box mein sab apps ek dusre
     * ke age-peeche/overlap hoke ghalat dikhti hain, jabke current
     * workspace theek dikhta hai (kyunke wahan coordinates real hote hain).
     *
     * Fix: overlap-test SIRF current_desktop group ke liye chalao (jahan
     * coordinates live/trustworthy hain). Jo bhi app wahan dialog ke
     * "real" neeche milti hai, us association ko turant _WM_DIALOG_OWNER
     * X property mein persist (save) kar dete hain — taake ye "asal stack"
     * (popup ab kis app ke upar hai) window-manager-level pe yaad rahe,
     * chahe workspace baad mein background/parked ho jaye. Background
     * groups ke liye is persisted owner (dialog_owner_idx) ke alawa koi
     * coordinate-guessing nahi karte — is se sirf WOHI app + uska popup
     * show hota hai jis par popup asal mein tha, baaki sab clean rehte hain.
     */
    int dialog_indices[MAX_CLIENTS];
    int ndialogs = 0;
    for (int di = 0; di < nclients; di++) {
      Client *dc = &clients[di];
      if (dc->desktop != grp->id || dc->mini_w <= 0 || dc->mini_h <= 0 ||
          mini_hidden[di] || !dc->is_dialog || dc->real_w <= 0 ||
          dc->real_h <= 0)
        continue;
      dialog_indices[ndialogs++] = di;
    }

    int is_live_group = (grp->id == current_desktop);
    (void)top_idx;

    if (reel_mode && is_live_group) {
      // Sirf yahan (live/current desktop) real coordinates par bharosa
      // karke dialog ke "asal neeche wali app" dhoondo, aur agar wo
      // pehle se stored dialog_owner_idx se ALAG hai (yani popup drag
      // hoke kisi doosri app par chala gaya hai), to naya owner turant
      // persist kar do taake background mein bhi ye sahi rahe.
      for (int dk = 0; dk < ndialogs; dk++) {
        Client *dc = &clients[dialog_indices[dk]];
        int dx1 = dc->real_x;
        int dy1 = dc->real_y;
        int dx2 = dc->real_x + dc->real_w;
        int dy2 = dc->real_y + dc->real_h;

        int best_idx = -1;
        int best_rank = -1;
        for (int i = 0; i < nclients; i++) {
          Client *cc = &clients[i];
          if (i == dialog_indices[dk] || cc->desktop != grp->id ||
              cc->is_dialog || cc->real_w <= 0 || cc->real_h <= 0)
            continue;
          int ax1 = cc->real_x;
          int ay1 = cc->real_y;
          int ax2 = cc->real_x + cc->real_w;
          int ay2 = cc->real_y + cc->real_h;
          if (ax1 < dx2 && ax2 > dx1 && ay1 < dy2 && ay2 > dy1) {
            // Agar ek se zyada apps overlap karein (rare), to jo real
            // Z-order mein sab se upar (dialog ke sab se qareeb) ho
            // wahi asal "neeche wali" app hai.
            if (client_stack_rank[i] > best_rank) {
              best_rank = client_stack_rank[i];
              best_idx = i;
            }
          }
        }

        if (best_idx >= 0 && best_idx != dc->dialog_owner_idx) {
          dc->dialog_owner_idx = best_idx;
          dc->dialog_owner_win = clients[best_idx].win;
          XChangeProperty(dpy, dc->win, A_WM_DIALOG_OWNER, XA_WINDOW, 32,
                          PropModeReplace,
                          (unsigned char *)&dc->dialog_owner_win, 1);
        }
      }
    }

    for (int i = 0; i < nclients; i++) {
      Client *cc = &clients[i];
      if (cc->desktop != grp->id || cc->mini_w <= 0 || cc->mini_h <= 0 ||
          mini_hidden[i])
        continue;

      // REEL/SLIDE mode: box mein EXACT wahi dikhao jo us workspace ki real
      // screen par hota hai (sirf geometry, koi force-show nahi).
      //  - LIVE workspace: real_x/real_y asal screen coordinates hain.
      //  - Inactive workspace: parked coordinates ASAL nahi hote (WM neighbor
      //    slides ko thore offset par park karta hai, jis se unka right hissa
      //    current app ke peeche nazar aata tha). Isliye workspace chhodte
      //    waqt ka saved snapshot (_WSO_SNAP) use hota hai.
      //  - Snapshot na ho (kabhi overview us workspace par live nahi khula):
      //    fallback = focused window + dialogs/owners + chhote popups.
      if (reel_mode) {
        if (cc->real_w <= 0 || cc->real_h <= 0)
          continue;
        int vis = 0;
        if (is_live_group || cc->snap_valid) {
          long px = is_live_group ? cc->real_x : cc->snap_x;
          long py = is_live_group ? cc->real_y : cc->snap_y;
          long pw = is_live_group ? cc->real_w : cc->snap_w;
          long ph = is_live_group ? cc->real_h : cc->snap_h;
          // Sirf client rect ka test (frame/border nahi): neighbor ka 2px
          // border-sliver kinare par fazool patti na banaye.
          long wx1 = px;
          long wy1 = py;
          long wx2 = px + pw;
          long wy2 = py + ph;
          long ix = (wx2 < sw ? wx2 : sw) - (wx1 > 0 ? wx1 : 0);
          long iy = (wy2 < sh ? wy2 : sh) - (wy1 > 0 ? wy1 : 0);
          vis = (ix >= 1 && iy >= 1);
        } else {
          vis = (i == top_idx) || cc->is_dialog;
          for (int dk = 0; !vis && dk < ndialogs; dk++) {
            if (clients[dialog_indices[dk]].dialog_owner_idx == i)
              vis = 1;
          }
          if (!vis && (long)cc->real_w * cc->real_h * 100 <
                          (long)sw * sh * 45)
            vis = 1; // chhota popup (audacity/ardour waghera)
        }
        if (!vis)
          continue;
      }

      draw_order[ndraw++] = i;
    }
    // Inactive reel workspace: jin windows ka snapshot hai unka asal z
    // (workspace chhodte waqt ka) use hota hai. Jis window ka snapshot NAHI
    // (snapshot ke BAAD khuli: mpv, popup waghera) wo naya hai, is liye
    // snapshot wali windows ke UPAR rakhte hain (apas mein real stack rank
    // se). Pehle ek bhi window ka snapshot na hota to poora workspace
    // parked-rank par chala jata tha aur chhoti nayi window bari purani
    // window ke peeche chhup jati thi.
    int use_snap = 0;
    int max_snap_z = 0;
    if (reel_mode && !is_live_group) {
      for (int a = 0; a < ndraw; a++) {
        Client *sc = &clients[draw_order[a]];
        if (sc->snap_valid) {
          use_snap = 1;
          if (sc->snap_z > max_snap_z)
            max_snap_z = sc->snap_z;
        }
      }
    }
    #define Z_KEY(ci)                                                          \
      (use_snap ? (clients[ci].snap_valid                                      \
                       ? clients[ci].snap_z                                    \
                       : max_snap_z + 1 + client_stack_rank[ci])               \
                : client_stack_rank[ci])
    // Chota insertion sort — group ke andar clients ki tadaad chhoti hoti
    // hai, isliye O(n^2) yahan koi masla nahi.
    for (int a = 1; a < ndraw; a++) {
      int key = draw_order[a];
      int b = a - 1;
      while (b >= 0 && Z_KEY(draw_order[b]) > Z_KEY(key)) {
        draw_order[b + 1] = draw_order[b];
        b--;
      }
      draw_order[b + 1] = key;
    }
    #undef Z_KEY

    for (int oi = 0; oi < ndraw; oi++) {
      int i = draw_order[oi];
      {
        Client *c = &clients[i];

        if (!c->is_dialog &&
            !(c->thumb_surf && c->real_w > 0 && c->real_h > 0)) {
          cairo_set_source_rgba(bcr, 0.04, 0.04, 0.07, 0.9);
          cairo_rectangle(bcr, c->mini_x, c->mini_y, c->mini_w, c->mini_h);
          cairo_fill(bcr);
        }

        if (c->thumb_surf && c->real_w > 0 && c->real_h > 0) {
          // mini_w/h ab already (non-uniform) stretched scale se calculate
          // hote hain taake box mein koi gap na aaye, isliye yahan bhi
          // thumbnail ko us hi rect mein bilkul fit (stretch) kiya jata hai
          // — dobara aspect-preserve karke letterbox gap paida nahi karna.
          double msx = (double)c->cmini_w / c->real_w;
          double msy = (double)c->cmini_h / c->real_h;
          // frame/titlebar/border wali jagah (agar hai) halke dark rang se
          // bharo, phir content upar.
          if (c->ext_l || c->ext_r || c->ext_t || c->ext_b) {
            // SIRF frame/border ki patti bharo (outer minus client rect,
            // even-odd), client area ke peeche kuch nahi — warna transparent
            // windows ke peeche dark fill aa jata aur transparency kam lagti.
            cairo_save(bcr);
            cairo_set_fill_rule(bcr, CAIRO_FILL_RULE_EVEN_ODD);
            cairo_set_source_rgba(bcr, 0.10, 0.10, 0.14, 0.35);
            cairo_rectangle(bcr, c->mini_x, c->mini_y, c->mini_w, c->mini_h);
            cairo_rectangle(bcr, c->cmini_x, c->cmini_y, c->cmini_w,
                            c->cmini_h);
            cairo_fill(bcr);
            cairo_restore(bcr);
          }
          if (DESKBOX_WIN_BACKING > 0.0) {
            cairo_set_source_rgba(bcr, 0.05, 0.05, 0.08, DESKBOX_WIN_BACKING);
            cairo_rectangle(bcr, c->cmini_x, c->cmini_y, c->cmini_w,
                            c->cmini_h);
            cairo_fill(bcr);
          }
          cairo_save(bcr);
          cairo_rectangle(bcr, c->cmini_x, c->cmini_y, c->cmini_w,
                          c->cmini_h);
          cairo_clip(bcr);
          cairo_translate(bcr, c->cmini_x, c->cmini_y);
          cairo_scale(bcr, msx, msy);
          cairo_set_source_surface(bcr, thumb_src(c), 0, 0);
          cairo_pattern_set_filter(cairo_get_source(bcr),
                                   CAIRO_FILTER_GOOD);
          cairo_paint(bcr);
          cairo_restore(bcr);
        } else if (c->icon) {
          int iw = cairo_image_surface_get_width(c->icon);
          int ih = cairo_image_surface_get_height(c->icon);
          double maxdim = c->mini_w < c->mini_h ? c->mini_w : c->mini_h;
          double mscale = (maxdim * 0.6) / (iw > ih ? iw : ih);
          cairo_save(bcr);
          cairo_translate(bcr,
                          c->mini_x + c->mini_w / 2.0 - (iw * mscale) / 2.0,
                          c->mini_y + c->mini_h / 2.0 - (ih * mscale) / 2.0);
          cairo_scale(bcr, mscale, mscale);
          cairo_set_source_surface(bcr, c->icon, 0, 0);
          cairo_paint(bcr);
          cairo_restore(bcr);
        }
      }
    }

    cairo_restore(bcr);

    if (use_group) {
      cairo_pop_group_to_source(bcr);
      cairo_paint_with_alpha(bcr, box_alpha);
    }

    // Border content ke baad draw hota hai (thumbnail ke upar) taake ye
    // hamesha crisp aur poori tarah visible rahe — content se dab/chhup
    // na jaye. Sab boxes par uniform thin blue border, selected ho ya na
    // ho color/width same rehta hai.
    cairo_set_source_rgba(bcr, 1, 1, 1, selected ? 0.0 : 0.22);
    cairo_set_line_width(bcr, 1.0);
    rounded_rect(bcr, grp->x + 0.5, grp->y + 0.5, grp->w - 1, grp->h - 1,
                 DESKBOX_RADIUS);
    cairo_stroke(bcr);

    // Desktop ka naam box ke neeche (KDE: "Desktop 1")
    draw_text_center(bcr, grp->name, grp->x + grp->w / 2.0,
                     grp->y + grp->h + 17, 11.5, grp->w + DESKBOX_PAD - 4,
                     selected ? 1.0 : 0.78, selected);

    // Keyboard focus abhi deskbar par ho aur ye wahi selected box ho, to
    // ek extra outer ring dikhao — taake "selected desktop" aur "keyboard
    // focus yahan hai" mein visually farq pata chale (KDE overview jese).
    if (selected && focus_area == FOCUS_AREA_DESKBAR) {
      cairo_set_source_rgba(bcr, 1.0, 1.0, 1.0, 0.95);
      cairo_set_line_width(bcr, 2.0);
      rounded_rect(bcr, grp->x - 6 + 0.5, grp->y - 6 + 0.5, grp->w + 12 - 1,
                   grp->h + 12 - 1, DESKBOX_RADIUS + 5);
      cairo_stroke(bcr);
    }
  }

  {
    double ax, ay, aw, ah;
    if (get_selection_anim_rect(&ax, &ay, &aw, &ah)) {
      cairo_save(bcr);
      cairo_set_source_rgba(bcr, 0.24, 0.56, 0.95, 1.0);
      cairo_set_line_width(bcr, 3.0);
      rounded_rect(bcr, ax - 1.5, ay - 1.5, aw + 3, ah + 3,
                   DESKBOX_RADIUS + 2);
      cairo_stroke(bcr);
      cairo_restore(bcr);
    }
  }

  // "+" tile (KDE jesa, abhi sirf visual) 
  if (ngroups > 0) {
    Group *lg = &groups[ngroups - 1];
    double bx = lg->x + lg->w + DESKBOX_PAD, by = lg->y;
    cairo_set_source_rgba(bcr, 1, 1, 1, 0.16);
    rounded_rect(bcr, bx, by, lg->w, lg->h, DESKBOX_RADIUS);
    cairo_fill(bcr);
    cairo_set_source_rgba(bcr, 1, 1, 1, 0.75);
    cairo_set_line_width(bcr, 5.0);
    double pcx = bx + lg->w / 2.0, pcy = by + lg->h / 2.0, pr = lg->h * 0.2;
    cairo_move_to(bcr, pcx - pr, pcy);
    cairo_line_to(bcr, pcx + pr, pcy);
    cairo_move_to(bcr, pcx, pcy - pr);
    cairo_line_to(bcr, pcx, pcy + pr);
    cairo_stroke(bcr);
  }

  if (deskbar_anim) {
    cairo_pop_group_to_source(bcr);
    cairo_paint_with_alpha(bcr, op);
    cairo_restore(bcr);
  }

  // Selection frame (picker/window-card section) ka target: card badalne par
  // frame slide karta hai. Open/close ya workspace-switch pop-in ke dauran
  // snap rehta hai (card ke apne transform ke saath draw hota hai).
  int foc_inflight = 0;
  double fa_x = 0, fa_y = 0, fa_w = 0, fa_h = 0;
  {
    int has = 0;
    double ax0 = 0, ay0 = 0, aw0 = 0, ah0 = 0;
    if (focus_area == FOCUS_AREA_GRID && focused_client_idx >= 0 &&
        focused_client_idx < nclients) {
      Client *fc = &clients[focused_client_idx];
      if (fc->desktop == selected_desktop && fc->w > 0 && fc->h > 0) {
        card_thumb_rect(fc, &ax0, &ay0, &aw0, &ah0);
        has = 1;
      }
    }
    if (!has) {
      foc_have = 0;
      foc_anim_active = 0;
    } else if (!foc_have || ov_busy || grid_anim_active) {
      foc_tx = ax0; foc_ty = ay0; foc_tw = aw0; foc_th = ah0;
      foc_have = 1;
      foc_anim_active = 0;
    } else if (fabs(ax0 - foc_tx) > 0.5 || fabs(ay0 - foc_ty) > 0.5 ||
               fabs(aw0 - foc_tw) > 0.5 || fabs(ah0 - foc_th) > 0.5) {
      double cx0, cy0, cw0, ch0;
      int inf0;
      foc_current(&cx0, &cy0, &cw0, &ch0, &inf0);
      foc_fx = cx0; foc_fy = cy0; foc_fw = cw0; foc_fh = ch0;
      foc_tx = ax0; foc_ty = ay0; foc_tw = aw0; foc_th = ah0;
      clock_gettime(CLOCK_MONOTONIC, &foc_ts);
      foc_anim_active = 1;
    }
    if (has)
      foc_current(&fa_x, &fa_y, &fa_w, &fa_h, &foc_inflight);
  }

  for (int i = 0; i < nclients; i++) {
    Client *c = &clients[i];
    if (c->desktop != selected_desktop || c->w <= 0 || c->h <= 0)
      continue;

    double tx, ty, tw, th;
    card_thumb_rect(c, &tx, &ty, &tw, &th);

    if (dnd_active && dnd_moved && i == dnd_client_idx) {
      cairo_save(bcr);
      cairo_set_source_rgba(bcr, 1, 1, 1, 0.22);
      double dashes[] = {6, 4};
      cairo_set_dash(bcr, dashes, 2, 0);
      cairo_set_line_width(bcr, 2.0);
      rounded_rect(bcr, tx + 1, ty + 1, tw - 2, th - 2, CARD_RADIUS);
      cairo_stroke(bcr);
      cairo_restore(bcr);
      continue;
    }

    // Zoom: open par window apni asal jagah se grid ke card tak, close par
    // wapas. Jin windows ka asal rect nahi (doosra desktop, minimized, ya
    // desktop switch) wo apne centre se scale+fade hoti hain.
    const int from_src = ov_busy && c->ov_src_ok && !wso_is_off("cards");
    double cp, ca, ta, crad;
    cairo_save(bcr);
    if (from_src) {
      cp = op;
      tx = c->ov_sx + (tx - c->ov_sx) * cp;
      ty = c->ov_sy + (ty - c->ov_sy) * cp;
      tw = c->ov_sw + (tw - c->ov_sw) * cp;
      th = c->ov_sh + (th - c->ov_sh) * cp;
      // pixel-snap: fractional rect se thumbnail/shadow edges shimmer karte hain
      tx = floor(tx + 0.5);
      ty = floor(ty + 0.5);
      tw = floor(tw + 0.5);
      th = floor(th + 0.5);
      // thumbnail hamesha opaque; shadow/border/title/icon baad mein fade-in
      ca = ov_clamp01((cp - 0.35) / 0.65);
      ca = ca * ca * (3.0 - 2.0 * ca);
      ta = 1.0;
      crad = CARD_RADIUS * cp;
    } else {
      cp = op * gp;
      ca = cp;
      ta = cp;
      crad = CARD_RADIUS;
      double gs = 0.85 + 0.15 * cp;
      double card_cx = c->x + c->w / 2.0, card_cy = c->y + c->h / 2.0;
      cairo_translate(bcr, card_cx, card_cy);
      cairo_scale(bcr, gs, gs);
      cairo_translate(bcr, -card_cx, -card_cy);
    }

    // soft layered drop shadow — SIRF card ke bahar (even-odd clip), taake
    // transparent/translucent windows ki opacity bilkul asal jaisi rahe aur
    // shadow unke andar se na jhalke. Koi dark backing bhi nahi.
    cairo_save(bcr);
    cairo_set_fill_rule(bcr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(bcr, tx - 40, ty - 40, tw + 80, th + 90);
    rounded_rect(bcr, tx, ty, tw, th, crad);
    cairo_clip(bcr);
    cairo_set_fill_rule(bcr, CAIRO_FILL_RULE_WINDING);
    for (int sh_i = 8; sh_i >= 1; sh_i--) {
      cairo_set_source_rgba(bcr, 0, 0, 0, 0.045 * ca);
      rounded_rect(bcr, tx - sh_i, ty - sh_i + 6, tw + sh_i * 2,
                   th + sh_i * 2, crad + sh_i);
      cairo_fill(bcr);
    }
    cairo_restore(bcr);

    if (c->thumb_surf && c->real_w > 0 && c->real_h > 0) {
      cairo_save(bcr);
      rounded_rect(bcr, tx, ty, tw, th, crad);
      cairo_clip(bcr);
      cairo_translate(bcr, tx, ty);
      cairo_surface_t *csrc = thumb_src(c);
      double rw = c->real_w, rh = c->real_h;
      if (ov_busy) {
        double mw, mh;
        cairo_surface_t *m = thumb_mip_for(c, tw, &mw, &mh);
        if (m) {
          csrc = m;
          rw = mw;
          rh = mh;
        }
      }
      cairo_scale(bcr, tw / rw, th / rh);
      cairo_set_source_surface(bcr, csrc, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(bcr),
                               ov_busy ? CAIRO_FILTER_BILINEAR
                                       : CAIRO_FILTER_GOOD);
      cairo_paint_with_alpha(bcr, ta);
      cairo_restore(bcr);
    } else if (c->icon) {
      int iw = cairo_image_surface_get_width(c->icon);
      int ih = cairo_image_surface_get_height(c->icon);
      double sc = 48.0 / (iw > ih ? iw : ih);
      cairo_save(bcr);
      cairo_translate(bcr, tx + tw / 2.0 - iw * sc / 2.0,
                      ty + th / 2.0 - ih * sc / 2.0);
      cairo_scale(bcr, sc, sc);
      cairo_set_source_surface(bcr, c->icon, 0, 0);
      cairo_paint_with_alpha(bcr, ta);
      cairo_restore(bcr);
    }

    // hairline edge (halki outer + andar ki highlight line)
    cairo_set_line_width(bcr, 1.0);
    cairo_set_source_rgba(bcr, 1, 1, 1, 0.24 * ca);
    rounded_rect(bcr, tx + 0.5, ty + 0.5, tw - 1, th - 1, crad);
    cairo_stroke(bcr);

    // Selection frame card ke SAATH, icon badge se PEHLE draw hota hai, taake
    // icon hamesha frame ke upar rahe (frame ke peeche na dikhe).
    if (focus_area == FOCUS_AREA_GRID && i == focused_client_idx &&
        !foc_inflight)
      draw_focus_frame(bcr, tx, ty, tw, th, crad, ca);

    // app icon thumbnail ke bottom-center par, gol backdrop ke saath
    if (c->icon && c->thumb_surf) {
      double icon_sz = 30.0;
      double icx = tx + tw / 2.0, icy = ty + th;
      int iw = cairo_image_surface_get_width(c->icon);
      int ih = cairo_image_surface_get_height(c->icon);
      double sc = icon_sz / (iw > ih ? iw : ih);

      cairo_set_source_rgba(bcr, 0, 0, 0, 0.25 * ca);
      cairo_arc(bcr, icx, icy + 2, icon_sz / 2 + 7, 0, 2 * M_PI);
      cairo_fill(bcr);
      cairo_set_source_rgba(bcr, 0.12, 0.12, 0.16, 0.92 * ca);
      cairo_arc(bcr, icx, icy, icon_sz / 2 + 6, 0, 2 * M_PI);
      cairo_fill_preserve(bcr);
      cairo_set_source_rgba(bcr, 1, 1, 1, 0.18 * ca);
      cairo_set_line_width(bcr, 1.0);
      cairo_stroke(bcr);

      cairo_save(bcr);
      cairo_translate(bcr, icx - iw * sc / 2.0, icy - ih * sc / 2.0);
      cairo_scale(bcr, sc, sc);
      cairo_set_source_surface(bcr, c->icon, 0, 0);
      cairo_paint_with_alpha(bcr, ca);
      cairo_restore(bcr);
    }

    // window title icon ke neeche
    {
      int is_foc = (focus_area == FOCUS_AREA_GRID && i == focused_client_idx);
      draw_text_center(bcr, c->title, tx + tw / 2.0, ty + th + 38, 11.5,
                       (double)c->w + MAIN_CARD_PAD - 6,
                       (is_foc ? 1.0 : 0.82) * ca, is_foc);
    }
    cairo_restore(bcr);
  }

  if (foc_inflight)
    draw_focus_frame(bcr, fa_x, fa_y, fa_w, fa_h, CARD_RADIUS, 1.0);

  if (dnd_active && dnd_moved && dnd_client_idx >= 0 &&
      dnd_client_idx < nclients) {
    Client *dc = &clients[dnd_client_idx];
    int fw = (int)(dc->w * 0.1);
    int fh = (int)(dc->h * 0.1);
    if (fw < 4)
      fw = 4;
    if (fh < 4)
      fh = 4;
    int fx = dnd_cur_x - fw / 2;
    int fy = dnd_cur_y - fh / 2;

    int cx = fx, cy = fy, cw = fw, ch = fh;
    if (dc->thumb_surf && dc->real_w > 0 && dc->real_h > 0) {
      double sx = (double)fw / dc->real_w;
      double sy = (double)fh / dc->real_h;
      double scale = sx < sy ? sx : sy;
      double dw = dc->real_w * scale, dh = dc->real_h * scale;
      cx = (int)(fx + (fw - dw) / 2.0);
      cy = (int)(fy + (fh - dh) / 2.0);
      cw = (int)dw;
      ch = (int)dh;
    }

    cairo_save(bcr);
    cairo_set_source_rgba(bcr, 0, 0, 0, 0.35);
    cairo_rectangle(bcr, cx + 6, cy + 8, cw, ch);
    cairo_fill(bcr);

    cairo_set_source_rgba(bcr, 0.08, 0.08, 0.12, 0.95);
    cairo_rectangle(bcr, cx, cy, cw, ch);
    cairo_fill(bcr);

    if (dc->thumb_surf && dc->real_w > 0 && dc->real_h > 0) {
      cairo_save(bcr);
      cairo_rectangle(bcr, cx, cy, cw, ch);
      cairo_clip(bcr);
      cairo_translate(bcr, cx, cy);
      cairo_scale(bcr, (double)cw / dc->real_w, (double)ch / dc->real_h);
      cairo_set_source_surface(bcr, dc->thumb_surf, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(bcr), CAIRO_FILTER_GOOD);
      cairo_paint(bcr);
      cairo_restore(bcr);
    } else if (dc->icon) {
      int iw = cairo_image_surface_get_width(dc->icon);
      int ih = cairo_image_surface_get_height(dc->icon);
      double scale = 48.0 / (iw > ih ? iw : ih);
      cairo_save(bcr);
      cairo_translate(bcr, cx + cw / 2.0 - (iw * scale) / 2.0,
                      cy + ch / 2.0 - (ih * scale) / 2.0);
      cairo_scale(bcr, scale, scale);
      cairo_set_source_surface(bcr, dc->icon, 0, 0);
      cairo_paint(bcr);
      cairo_restore(bcr);
    }

    cairo_set_source_rgba(bcr, 0.55, 0.78, 1.0, 1.0);
    cairo_set_line_width(bcr, 2.5);
    cairo_rectangle(bcr, cx + 1, cy + 1, cw - 2, ch - 2);
    cairo_stroke(bcr);
    cairo_restore(bcr);
  }

  if (launching) {
    cairo_pop_group_to_source(bcr);
    cairo_paint_with_alpha(bcr, lalpha);
    cairo_restore(bcr);
  }

  cairo_set_source_surface(cr, bufsurf, 0, 0);
  cairo_paint(cr);
  cairo_surface_flush(csurf);
  XFlush(dpy);

  if (debug_enabled && ov_busy) {
    static struct timespec dbg_prev = {0, 0};
    static int dbg_n = 0;
    struct timespec dbg_t1;
    clock_gettime(CLOCK_MONOTONIC, &dbg_t1);
    double cost = (dbg_t1.tv_sec - dbg_t0.tv_sec) * 1000.0 +
                  (dbg_t1.tv_nsec - dbg_t0.tv_nsec) / 1e6;
    double gap = (dbg_t0.tv_sec - dbg_prev.tv_sec) * 1000.0 +
                 (dbg_t0.tv_nsec - dbg_prev.tv_nsec) / 1e6;
    if (gap > 500.0)
      dbg_n = 0; // nayi animation
    int dbg_i = dbg_n++;
    fprintf(stderr, "[wsoverview] anim frame %d: draw=%.1fms gap=%.1fms op=%.3f\n",
            dbg_i, cost, dbg_i == 0 ? 0.0 : gap, op);
    dbg_prev = dbg_t0;
  }

  ov_clock_after_draw();
  if (!any_anim_active())
    free_thumb_caches();
}

// wm.c sirf _NET_ACTIVE_WINDOW ke woh requests maanta hai jinka source
// indication 2 (pager/user) ho; source 0/1 ko ignore kar deta hai (taake
// browser jese apps workspace na kheench lein). Pehle yahan 1 bheja ja
// raha tha, is liye WM request ignore karta tha aur sirf neeche wala direct
// XSetInputFocus chalta tha: focus badal jata tha lekin window/workspace
// switch nahi hota tha. Ab source = 2 bhejte hain, aur focus/raise ka kaam
// poori tarah WM par chhor dete hain (direct XMapRaised/XSetInputFocus WM
// ki state se takrate hain).
static void send_activate_messages(Client *c) {
  XClientMessageEvent ev = {0};
  ev.type = ClientMessage;
  ev.window = c->win;
  ev.message_type = A_NET_ACTIVE_WINDOW;
  ev.format = 32;
  ev.data.l[0] = 2; // source indication: pager
  ev.data.l[1] = CurrentTime;
  ev.data.l[2] = None;
  XSendEvent(dpy, root, False,
             SubstructureRedirectMask | SubstructureNotifyMask, (XEvent *)&ev);
  XFlush(dpy);
}

// Escape/'w' se overview band hone par (bina kisi app select kiye) focus
// ko explicitly wapas usi window par le jaane ke liye flag — warna
// overview destroy hone ke baad WM ka default/focus-follows-mouse
// behavior jo bhi window cursor ke neeche ho usko focus de deta hai.
static int did_activate = 0;

static void activate(Client *c) {
  did_activate = 1;

  // WM ka _NET_ACTIVE_WINDOW handler khud workspace switch bhi karta hai
  // (switch_workspace + jump_reel_focus), is liye alag se
  // _NET_CURRENT_DESKTOP bhejne ki zaroorat nahi.
  send_activate_messages(c);
  XSync(dpy, False);
  usleep(30000);
}

// Enter / click par smooth close.
// 1) ov_begin_close() PEHLE: sources window ki asal jagah se freeze hote hain.
// 2) WM ko activate/switch ANIMATION KHATAM hone par bhejte hain (neeche
//    flush_pending_activate), warna WM target window ko override-redirect
//    overview ke UPAR raise kar deta hai aur wo animation ke beech mein
//    achanak pop ho jati hai (yehi "glitch" tha). Animation ka akhri frame
//    window ki asal jagah par hota hai, isliye handover seamless hota hai.
static void switch_real_desktop(long desktop_id);
static Window pending_activate_win = None;
static long pending_switch_desktop = -1;
static long pending_target_desktop = -1;

static void close_and_activate(Client *c) {
  if (ov_phase == OV_CLOSING)
    return; // double Enter / double click ignore
  ov_begin_close();
  if (c) {
    if (!c->ov_src_ok) {
      // Dusre desktop ki window: asal rect nahi — screen ke beech se zoom.
      double w = c->real_w > 0 ? c->real_w : sw * 0.8;
      double h = c->real_h > 0 ? c->real_h : sh * 0.8;
      if (w > sw) w = sw;
      if (h > sh) h = sh;
      c->ov_sx = (sw - w) / 2.0;
      c->ov_sy = (sh - h) / 2.0;
      c->ov_sw = w;
      c->ov_sh = h;
      c->ov_src_ok = 1;
    }
    did_activate = 1;
    pending_activate_win = c->win;
    pending_target_desktop = c->desktop;
  }
}

static void close_and_switch_desktop(long desktop_id) {
  if (ov_phase == OV_CLOSING)
    return;
  ov_begin_close();
  did_activate = 1;
  pending_switch_desktop = desktop_id;
  pending_target_desktop = desktop_id;
}

static long read_current_desktop_now(void) {
  unsigned long dn;
  unsigned char *cd = get_prop(root, A_NET_CURRENT_DESKTOP, XA_CARDINAL, &dn);
  long v = -1;
  if (cd) {
    v = *(long *)cd;
    XFree(cd);
  }
  return v;
}

// Close animation ke BAAD, overview abhi upar hai: ab WM ko bhejo, aur
// switch poora hone tak (max ~200ms) overview ko hi dikhne do, phir hi
// overview destroy hoga. Is se na purana desktop flash hota hai na window
// beech mein pop hoti hai.
static void flush_pending_activate(void) {
  if (pending_activate_win == None && pending_switch_desktop < 0)
    return;
  long before = read_current_desktop_now();
  if (pending_activate_win != None) {
    Client tmp = {0};
    tmp.win = pending_activate_win;
    send_activate_messages(&tmp);
  } else {
    switch_real_desktop(pending_switch_desktop);
  }
  XSync(dpy, False);
  int need_switch = (pending_target_desktop >= 0 && before >= 0 &&
                     pending_target_desktop != before);
  for (int i = 0; i < 20; i++) {
    usleep(10000);
    XRaiseWindow(dpy, overview); // WM ne restack kiya ho to wapas upar
    XFlush(dpy);
    if (!need_switch && i >= 1)
      break; // same desktop: sirf focus/raise settle hone do (~20ms)
    if (need_switch && read_current_desktop_now() == pending_target_desktop &&
        i >= 3)
      break; // switch ho gaya + thora settle
  }
  pending_activate_win = None;
  pending_switch_desktop = -1;
}

static Client *client_at(int x, int y) {
  for (int i = 0; i < nclients; i++) {
    Client *c = &clients[i];
    if (c->w <= 0 || c->h <= 0) {
      continue;
    }
    if (x >= c->x && x <= c->x + c->w && y >= c->y && y <= c->y + c->h)
      return c;
  }
  return NULL;
}

static int desktop_box_at(int x, int y, int *hit) {
  *hit = 0;
  for (int g = 0; g < ngroups; g++) {
    Group *grp = &groups[g];
    if (x >= grp->x && x <= grp->x + grp->w && y >= grp->y &&
        y <= grp->y + grp->h) {
      *hit = 1;
      return g;
    }
  }
  return -1;
}

// Underlying WM kabhi kabhi ek tracked client window ko (desktop-move,
// resize, ya kisi aur wajah se) restack/remap kar deta hai, jis se wo
// hamare override-redirect `overview` window k UPAR aa jati hai aur
// overview aese nazar aata hai jese khula hi na ho. Isi liye har us
// jagah call karo jahan client ki MapNotify/ConfigureNotify ya
// desktop-move ho rahi ho, taake overview hamesha sab se upar rahe.
static void raise_overview(void) {
  XRaiseWindow(dpy, overview);
  XFlush(dpy);
}

static void move_client_to_desktop(Client *c, long new_desktop) {
  XClientMessageEvent ev = {0};
  ev.type = ClientMessage;
  ev.window = c->win;
  ev.message_type = A_NET_WM_DESKTOP;
  ev.format = 32;
  ev.data.l[0] = new_desktop;
  ev.data.l[1] = 2;
  XSendEvent(dpy, root, False,
             SubstructureRedirectMask | SubstructureNotifyMask, (XEvent *)&ev);
  XFlush(dpy);
  c->desktop = new_desktop;
  selected_desktop = new_desktop;

  XSync(dpy, False);
  usleep(30000);
}

static void switch_real_desktop(long desktop_id) {
  did_activate = 1;
  if (!have_desktops)
    return;
  XClientMessageEvent ev = {0};
  ev.type = ClientMessage;
  ev.window = root;
  ev.message_type = A_NET_CURRENT_DESKTOP;
  ev.format = 32;
  ev.data.l[0] = desktop_id;
  ev.data.l[1] = CurrentTime;
  XSendEvent(dpy, root, False,
             SubstructureRedirectMask | SubstructureNotifyMask, (XEvent *)&ev);
  XFlush(dpy);
}

static void switch_desktop_by_delta(int delta) {
  int idx = 0;
  for (int g = 0; g < ngroups; g++) {
    if (groups[g].id == selected_desktop) {
      idx = g;
      break;
    }
  }
  idx += delta;
  if (idx < 0)
    idx = ngroups - 1;
  if (idx >= ngroups)
    idx = 0;
  set_selected_desktop(groups[idx].id);
  layout_main_grid();
  need_redraw = 1;
}

static int move_focus(KeySym ks) {
  int cand[MAX_CLIENTS], ncand = 0;
  for (int i = 0; i < nclients; i++) {
    if (clients[i].desktop == selected_desktop && clients[i].w > 0 &&
        clients[i].h > 0)
      cand[ncand++] = i;
  }
  if (ncand == 0)
    return 0;

  if (focused_client_idx < 0) {
    focused_client_idx = cand[0];
    return 1;
  }

  Client *cur = &clients[focused_client_idx];
  double fx = cur->x + cur->w / 2.0, fy = cur->y + cur->h / 2.0;

  int best = -1;
  double best_score = 1e18;
  for (int k = 0; k < ncand; k++) {
    int i = cand[k];
    if (i == focused_client_idx)
      continue;
    Client *c = &clients[i];
    double cx = c->x + c->w / 2.0, cy = c->y + c->h / 2.0;
    double dx = cx - fx, dy = cy - fy;

    int ok = 0;
    double primary = 0, perp = 0;
    if (ks == XK_Left) {
      ok = dx < -4;
      primary = -dx;
      perp = fabs(dy);
    } else if (ks == XK_Right) {
      ok = dx > 4;
      primary = dx;
      perp = fabs(dy);
    } else if (ks == XK_Up) {
      ok = dy < -4;
      primary = -dy;
      perp = fabs(dx);
    } else if (ks == XK_Down) {
      ok = dy > 4;
      primary = dy;
      perp = fabs(dx);
    }
    if (!ok)
      continue;

    double score = primary + perp * 2.0;
    if (score < best_score) {
      best_score = score;
      best = i;
    }
  }

  if (best >= 0) {
    focused_client_idx = best;
    return 1;
  }
  return 0;
}

static void acquire_compositing_manager(void) {
  if (!have_composite)
    return;

  char sel_name[32];
  snprintf(sel_name, sizeof(sel_name), "_NET_WM_CM_S%d", scr);
  Atom cm_atom = XInternAtom(dpy, sel_name, False);

  Window existing = XGetSelectionOwner(dpy, cm_atom);
  if (existing != None) {
    return;
  }

  cm_owner_win = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
  XSetSelectionOwner(dpy, cm_atom, cm_owner_win, CurrentTime);

  if (XGetSelectionOwner(dpy, cm_atom) == cm_owner_win) {
    became_cm = 1;
  } else {
    XDestroyWindow(dpy, cm_owner_win);
    cm_owner_win = None;
  }
}

static void release_compositing_manager(void) {
  if (became_cm && cm_owner_win != None) {
    XDestroyWindow(dpy, cm_owner_win);
    cm_owner_win = None;
    became_cm = 0;
  }
}

static int x_error_handler(Display *d, XErrorEvent *e) {
  char msg[256];
  XGetErrorText(d, e->error_code, msg, sizeof(msg));
  fprintf(stderr, "wsoverview: X error ignored: %s (request %d.%d)\n", msg,
          e->request_code, e->minor_code);
  return 0;
}

// ---------------------------------------------------------------------
// Snapshot daemon: "wsoverview --daemon"
//
// Inactive reel workspace ka asal geometry/z-order X se dobara padha nahi
// ja sakta (WM windows ko parked coordinates par rakhta hai), isliye sirf
// wo record kaam ka hai jo workspace LIVE hone ke waqt liya gaya ho. Pehle ye
// sirf overview khulte waqt (aur sirf current workspace ka) hota tha, is
// liye jis workspace par overview na khula ho wahan nayi window (mpv,
// popup) ka snapshot hi nahi hota tha. Ye daemon live workspace ke badalne
// par (khulna/move/resize/restack/focus) snapshot khud update karta hai.
//
// Safety: har event par deadline aage barhti hai aur snapshot sirf shanti
// (quiet) ke baad hota hai; workspace switch ke baad zyada der (SETTLE_DESK)
// ruka jata hai taake parking ke beech ke coordinates save na hon. Snapshot
// hamesha current_desktop FRESH padh kar uski windows ka hota hai.
// ---------------------------------------------------------------------
#define SNAP_SETTLE_MS 200
#define SNAP_SETTLE_DESK_MS 450

static void load_clients_light(void) {
  nclients = 0;
  unsigned long n = 0;
  unsigned char *data = get_prop(root, A_NET_CLIENT_LIST, XA_WINDOW, &n);
  if (data) {
    Window *wins = (Window *)data;
    for (unsigned long i = 0; i < n && nclients < MAX_CLIENTS; i++) {
      XWindowAttributes wa;
      if (!XGetWindowAttributes(dpy, wins[i], &wa) || wa.override_redirect)
        continue;
      Client *c = &clients[nclients++];
      memset(c, 0, sizeof *c);
      c->win = wins[i];
      c->desktop = get_window_desktop(wins[i]);
      Window child;
      int rx, ry;
      if (XTranslateCoordinates(dpy, c->win, root, 0, 0, &rx, &ry, &child)) {
        c->real_x = rx;
        c->real_y = ry;
      } else {
        c->real_x = wa.x;
        c->real_y = wa.y;
      }
      c->real_w = wa.width;
      c->real_h = wa.height;
      c->frame_win = None;
    }
    XFree(data);
  }
  unsigned long dn;
  unsigned char *nd = get_prop(root, A_NET_NUMBER_OF_DESKTOPS, XA_CARDINAL, &dn);
  have_desktops = (nd != NULL);
  if (nd)
    XFree(nd);
  unsigned char *cd = get_prop(root, A_NET_CURRENT_DESKTOP, XA_CARDINAL, &dn);
  if (cd) {
    current_desktop = *(long *)cd;
    XFree(cd);
  }
}

static double ts_ms_until(const struct timespec *deadline) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (deadline->tv_sec - now.tv_sec) * 1000.0 +
         (deadline->tv_nsec - now.tv_nsec) / 1e6;
}

static void ts_set_after(struct timespec *t, long ms) {
  clock_gettime(CLOCK_MONOTONIC, t);
  t->tv_sec += ms / 1000;
  t->tv_nsec += (ms % 1000) * 1000000L;
  if (t->tv_nsec >= 1000000000L) {
    t->tv_sec++;
    t->tv_nsec -= 1000000000L;
  }
}

static void daemon_selection_name(char *buf, size_t n) {
  snprintf(buf, n, "_WSO_DAEMON_S%d", scr);
}

static int run_daemon(void) {
  char selname[40];
  daemon_selection_name(selname, sizeof selname);
  Atom sel = XInternAtom(dpy, selname, False);
  if (XGetSelectionOwner(dpy, sel) != None)
    return 0; // pehle se chal raha hai
  Window own = XCreateSimpleWindow(dpy, root, -1, -1, 1, 1, 0, 0, 0);
  XSetSelectionOwner(dpy, sel, own, CurrentTime);
  if (XGetSelectionOwner(dpy, sel) != own)
    return 0;

  init_atoms();
  have_composite = 0;
  for (int i = 0; i < MAX_DESKTOPS; i++) {
    last_focused[i] = None;
    workspace_mode[i] = -1;
  }
  XSelectInput(dpy, root, PropertyChangeMask | SubstructureNotifyMask);

  struct timespec deadline;
  ts_set_after(&deadline, SNAP_SETTLE_MS);
  int pending = 1; // shuru mein ek snapshot
  int xfd = ConnectionNumber(dpy);

  for (;;) {
    while (XPending(dpy)) {
      XEvent ev;
      XNextEvent(dpy, &ev);
      long settle = 0;
      switch (ev.type) {
      case PropertyNotify:
        if (ev.xproperty.window != root)
          break;
        if (ev.xproperty.atom == A_NET_CURRENT_DESKTOP)
          settle = SNAP_SETTLE_DESK_MS;
        else if (ev.xproperty.atom == A_NET_CLIENT_LIST ||
                 ev.xproperty.atom == A_NET_ACTIVE_WINDOW ||
                 ev.xproperty.atom == A_WM_WORKSPACE_MODE)
          settle = SNAP_SETTLE_MS;
        break;
      case ConfigureNotify:
      case MapNotify:
      case UnmapNotify:
      case CreateNotify:
      case DestroyNotify:
      case ReparentNotify:
        settle = SNAP_SETTLE_MS;
        break;
      default:
        break;
      }
      if (settle) {
        struct timespec nd;
        ts_set_after(&nd, settle);
        // deadline sirf aage barhti hai (desktop-switch wali lambi wait
        // chhoti event se kam na ho jaye)
        if (!pending || ts_ms_until(&nd) > ts_ms_until(&deadline))
          deadline = nd;
        pending = 1;
      }
    }

    if (pending) {
      double rem = ts_ms_until(&deadline);
      if (rem <= 0) {
        pending = 0;
        load_clients_light();
        load_workspace_modes_from_wm();
        save_live_snapshot();
        if (debug_enabled)
          fprintf(stderr, "[wsoverview-daemon] snapshot desk=%ld clients=%d\n",
                  current_desktop, nclients);
        continue;
      }
      fd_set fds;
      FD_ZERO(&fds);
      FD_SET(xfd, &fds);
      struct timeval tv;
      tv.tv_sec = (long)(rem / 1000.0);
      tv.tv_usec = (long)((rem - tv.tv_sec * 1000.0) * 1000.0) + 1000;
      select(xfd + 1, &fds, NULL, NULL, &tv);
    } else {
      fd_set fds;
      FD_ZERO(&fds);
      FD_SET(xfd, &fds);
      select(xfd + 1, &fds, NULL, NULL, NULL);
    }
  }
  return 0;
}

// Overview khulte hi daemon na chal raha ho to alag process mein shuru kar
// do (WSOVERVIEW_NO_DAEMON set ho to nahi). Behtar hai ke session
// autostart mein bhi "wsoverview --daemon &" laga lein.
static void spawn_daemon_if_needed(void) {
  if (getenv("WSOVERVIEW_NO_DAEMON"))
    return;
  char selname[40];
  daemon_selection_name(selname, sizeof selname);
  Atom sel = XInternAtom(dpy, selname, False);
  if (XGetSelectionOwner(dpy, sel) != None)
    return;
  signal(SIGCHLD, SIG_IGN);
  pid_t pid = fork();
  if (pid == 0) {
    setsid();
    if (!debug_enabled) {
      if (!freopen("/dev/null", "w", stderr)) {
      }
    }
    if (!freopen("/dev/null", "r", stdin)) {
    }
    execl("/proc/self/exe", "wsoverview", "--daemon", (char *)NULL);
    _exit(1);
  }
}

int main(int argc, char **argv) {
  XSetErrorHandler(x_error_handler);

  debug_enabled = getenv("WSOVERVIEW_DEBUG") != NULL;
  wso_off = getenv("WSO_OFF");

  dpy = XOpenDisplay(NULL);
  if (!dpy) {
    fprintf(stderr, "wsoverview: X display nahi khul saka\n");
    return 1;
  }
  scr = DefaultScreen(dpy);
  root = RootWindow(dpy, scr);
  root_visual = DefaultVisual(dpy, scr);
  sw = DisplayWidth(dpy, scr);
  sh = DisplayHeight(dpy, scr);

  // "wsoverview --snap": overview khole BAGAIR live reel workspace ka asal
  // geometry/z-order windows par save kar ke fauran exit. Isay WM ke
  // switch_workspace() se (workspace chhodne se PEHLE) ya workspace-switch
  // keybinding se chalao taake overview ke bagair switch karne par bhi
  // snapshot fresh rahe aur doosre workspaces ke boxes hamesha real screen
  // jaise dikhen.
  if (argc > 1 && strcmp(argv[1], "--snap") == 0) {
    init_atoms();
    have_composite = 0; // koi redirect/thumbnail nahi, sirf geometry
    for (int i = 0; i < MAX_DESKTOPS; i++) {
      last_focused[i] = None;
      workspace_mode[i] = -1;
    }
    load_clients();
    load_workspace_modes_from_wm();
    save_live_snapshot();
    XSync(dpy, False);
    XCloseDisplay(dpy);
    return 0;
  }

  if (argc > 1 && strcmp(argv[1], "--daemon") == 0) {
    int rc = run_daemon();
    XCloseDisplay(dpy);
    return rc;
  }
  spawn_daemon_if_needed();

  int ev_base, err_base;
  have_composite = XCompositeQueryExtension(dpy, &ev_base, &err_base);
  have_damage = XDamageQueryExtension(dpy, &damage_evt_base, &damage_err_base);
  if (!have_composite) {
    fprintf(stderr, "wsoverview: XComposite extension nahi mila — "
                    "sirf icon+naam dikhega, live thumbnails nahi.\n");
  }

  acquire_compositing_manager();

  init_atoms();
  // Pehle live wallpaper window (xwinwrap wagera) dhoondo — agar mil
  // jaye to usko composite kar ke istemal karo. Warna purane
  // _XROOTPMAP_ID/ESETROOT_PMAP_ID atom wale static wallpaper par
  // fallback karo.
  if (!setup_live_wallpaper())
    wallpaper_surf = get_wallpaper_surface();
  build_wallpaper_thumbnail();
  build_blurred_background();
  if (debug_enabled)
    fprintf(stderr, "[wsoverview] wallpaper=%dx%d screen=%dx%d\n",
            wallpaper_w, wallpaper_h, sw, sh);
  for (int i = 0; i < MAX_DESKTOPS; i++)
    last_focused[i] = None;
  for (int i = 0; i < MAX_DESKTOPS; i++)
    workspace_mode[i] = -1;
  load_clients();

  if (active_window != None) {
    for (int i = 0; i < nclients; i++) {
      if (clients[i].win == active_window) {
        long d = clients[i].desktop;

        if (d >= 0 && d < MAX_DESKTOPS)
          last_focused[d] = active_window;

        break;
      }
    }
  }

  load_last_focus_from_wm();
  load_workspace_modes_from_wm();
  detect_slide_hidden();
  layout();
  save_live_snapshot();
  XSelectInput(dpy, root, PropertyChangeMask);
  XSetWindowAttributes swa;
  swa.override_redirect = True;
  swa.background_pixel = BlackPixel(dpy, scr);
  swa.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask |
                   ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                   StructureNotifyMask;

  overview =
      XCreateWindow(dpy, root, 0, 0, sw, sh, 0, DefaultDepth(dpy, scr),
                    InputOutput, DefaultVisual(dpy, scr),
                    CWOverrideRedirect | CWBackPixel | CWEventMask, &swa);

  XStoreName(dpy, overview, "wsoverview");

  bufsurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
  bcr = cairo_create(bufsurf);
  init_bg_pm = XCreatePixmap(dpy, root, sw, sh, DefaultDepth(dpy, scr));
  csurf = cairo_xlib_surface_create(dpy, init_bg_pm, DefaultVisual(dpy, scr),
                                    sw, sh);
  cr = cairo_create(csurf);
  // Pehla frame (map se pehle ka background) progress 0 par draw ho taake
  // cards/panel poore size mein ek dam flash na karein.
  ov_begin_open();
  draw();
  XSetWindowBackgroundPixmap(dpy, overview, init_bg_pm);
  cairo_destroy(cr);
  cairo_surface_destroy(csurf);
  csurf =
      cairo_xlib_surface_create(dpy, overview, DefaultVisual(dpy, scr), sw, sh);
  cr = cairo_create(csurf);

  // Buffer ab window ke surface se "similar" image hai: cairo ise MIT-SHM se
  // upload karta hai (socket par poori screen copy nahi) -> har frame sasta.
  {
    cairo_t *old_bcr = bcr;
    cairo_surface_t *old_buf = bufsurf;
    cairo_surface_t *nb = cairo_surface_create_similar_image(
        csurf, CAIRO_FORMAT_ARGB32, sw, sh);
    if (cairo_surface_status(nb) == CAIRO_STATUS_SUCCESS) {
      bufsurf = nb;
      bcr = cairo_create(bufsurf);
      cairo_destroy(old_bcr);
      cairo_surface_destroy(old_buf);
    } else {
      cairo_surface_destroy(nb);
    }
  }

  XMapRaised(dpy, overview);

  XEvent me;
  do {
    XWindowEvent(dpy, overview, StructureNotifyMask, &me);
  } while (me.type != MapNotify);
  int kb_status = -1;
  for (int tries = 0; tries < 50 && kb_status != GrabSuccess; tries++) {
    kb_status = XGrabKeyboard(dpy, overview, False, GrabModeAsync,
                              GrabModeAsync, CurrentTime);
    if (kb_status != GrabSuccess)
      usleep(2000);
  }
  if (kb_status != GrabSuccess) {
    fprintf(stderr,
            "wsoverview: keyboard grab fail (status %d) — "
            "Escape/q shayad kaam na karein\n",
            kb_status);
  }

  int ptr_status = -1;
  for (int tries = 0; tries < 50 && ptr_status != GrabSuccess; tries++) {
    ptr_status =
        XGrabPointer(dpy, overview, True,
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
    if (ptr_status != GrabSuccess)
      usleep(2000);
  }

  XSetInputFocus(dpy, overview, RevertToParent, CurrentTime);

  // Ab overview visible ho chuka hai — launch fade+scale-in aur cards ka
  // pehla pop-in yahan se shuru karo taake pehla frame hi animate ho.
  // Overview ab visible hai: grid/panel ease-in-out animation yahin se
  // shuru karo.
  ov_restart_open_clock();
  need_redraw = 1;

  int running = 1;
  XEvent ev;
  int xfd = ConnectionNumber(dpy);
  struct timespec last_wp_check = {0, 0};
  while (running) {
    // Close animation khatam: ab overview band karo.
    if (ov_close_done)
      break;
    {
      // live wallpaper start/stop/badalne ka pata lagane ke liye ~1s polling
      struct timespec nowt;
      clock_gettime(CLOCK_MONOTONIC, &nowt);
      double el = (nowt.tv_sec - last_wp_check.tv_sec) * 1000.0 +
                  (nowt.tv_nsec - last_wp_check.tv_nsec) / 1e6;
      if (el >= 1000.0) {
        last_wp_check = nowt;
        check_wallpaper_change();
      }
    }
    if (XPending(dpy) == 0) {
      fd_set fds;
      FD_ZERO(&fds);
      FD_SET(xfd, &fds);
      int animating = any_anim_active();
      // Pehle har draw ke baad poora 16ms aur sota tha (frame = draw + 16ms
      // => ~40fps). Ab deadline-based: sirf bacha hua waqt (60fps).
      long frame_us = animating ? 16667L : FRAME_INTERVAL_MS * 1000L;
      struct timespec nwp;
      clock_gettime(CLOCK_MONOTONIC, &nwp);
      long since_us = (nwp.tv_sec - last_draw_ts.tv_sec) * 1000000L +
                      (nwp.tv_nsec - last_draw_ts.tv_nsec) / 1000L;
      long rem_us = frame_us - since_us;
      if (rem_us < 0)
        rem_us = 0;
      if (rem_us > frame_us)
        rem_us = frame_us;
      struct timeval tv = {0, rem_us};
      struct timeval idle_tv = {1, 0};
      int sr = select(xfd + 1, &fds, NULL, NULL,
                      (need_redraw || animating || blur_stale || wp_dirty)
                          ? &tv
                          : &idle_tv);
      if (sr == 0 && !(need_redraw || animating)) {
        if (blur_stale || wp_dirty) {
          service_live_wallpaper();
          if (!blur_stale && !wp_dirty)
            need_redraw = 1; // thumbnail/blur aakhir mein update ho gaye
        }
        continue; // idle timeout: loop top wallpaper check chalega
      }
      if (sr == 0 && (need_redraw || animating)) {
        /* timed out waiting for events with a paced redraw still
         *           pending (e.g. the last damage burst tapered off) - flush
         *           it now instead of waiting indefinitely for the next event
         * animating hote hue kam interval par tick karte rehte hain taake
         * selection-slide/launch/grid animations smooth dikhein, khatam
         * hote hi wapas normal pacing par chale jaate hain */
        service_live_wallpaper();
        clock_gettime(CLOCK_MONOTONIC, &last_draw_ts); // frame START time
        draw();
        need_redraw = any_anim_active() ? 1 : 0;
        continue;
      }
      if (XPending(dpy) == 0)
        continue;
    }
    XNextEvent(dpy, &ev);

    // Close animation ke dauran input aur layout badalne wale events ignore
    // karo (cards ka destination/source freeze rehna chahiye).
    if (ov_phase == OV_CLOSING) {
      switch (ev.type) {
      case KeyPress:
      case KeyRelease:
      case ButtonPress:
      case ButtonRelease:
      case MotionNotify:
      case PropertyNotify:
      case ConfigureNotify:
      case MapNotify:
      case UnmapNotify:
        if (ev.type == MapNotify || ev.type == ConfigureNotify)
          raise_overview();
        continue;
      default:
        break;
      }
    }

    // Live wallpaper window remap/resize hui to named pixmap invalid ho
    // chuka hota hai (frozen frame dikhta rehta hai) — dobara setup karo.
    if (xwinwrap_win != None && ev.xany.window == xwinwrap_win) {
      int redo = 0;
      if (ev.type == MapNotify || ev.type == UnmapNotify)
        redo = 1;
      else if (ev.type == ConfigureNotify &&
               (ev.xconfigure.width != wallpaper_w ||
                ev.xconfigure.height != wallpaper_h))
        redo = 1;
      if (redo) {
        reload_wallpaper();
        continue;
      }
    }

    switch (ev.type) {

    case PropertyNotify: {

      if (ev.xproperty.window != root)
        break;

      int changed = 0;

      if (ev.xproperty.atom == A_NET_ACTIVE_WINDOW) {

        unsigned long n;
        unsigned char *data =
            get_prop(root, A_NET_ACTIVE_WINDOW, XA_WINDOW, &n);

        Window new_active = None;

        if (data && n > 0) {
          new_active = *(Window *)data;
          XFree(data);
        }

        if (new_active != active_window) {

          active_window = new_active;

          for (int i = 0; i < nclients; i++) {

            if (clients[i].win != active_window)
              continue;

            long d = clients[i].desktop;

            if (d >= 0 && d < MAX_DESKTOPS)
              last_focused[d] = active_window;

            break;
          }

          changed = 1;
        }
      } else if (ev.xproperty.atom == A_WM_LAST_FOCUS_PER_WS) {
        load_last_focus_from_wm();
        changed = 1;
      } else if (ev.xproperty.atom == A_WM_WORKSPACE_MODE) {
        load_workspace_modes_from_wm();
        changed = 1;
      } else if (ev.xproperty.atom == A_NET_CURRENT_DESKTOP) {
        unsigned long n;
        unsigned char *data =
            get_prop(root, A_NET_CURRENT_DESKTOP, XA_CARDINAL, &n);
        if (data && n > 0) {
          long new_desktop = *(long *)data;
          XFree(data);
          if (new_desktop != current_desktop) {
            current_desktop = new_desktop;
            set_selected_desktop(current_desktop);
            changed = 1;
          }
        }
      } else if (ev.xproperty.atom == A_NET_CLIENT_LIST) {
        // Naya app launch/close hone par WM yeh property update karta
        // hai. Pehle yahan koi handling nahi thi, is liye overview ko
        // naye window ka pata hi nahi chalta tha aur naya app iske
        // upar khul jata tha. Purane clients ke thumbnail resources
        // free karo (warna load_clients() dobara call karne par leak
        // ho jayenge), phir list reload karo.
        for (int i = 0; i < nclients; i++)
          free_thumbnail(&clients[i]);
        load_clients();
        changed = 1;
      } else if (ev.xproperty.atom == A_XROOTPMAP_ID ||
                 ev.xproperty.atom == A_ESETROOT_PMAP_ID) {
        // Static wallpaper setter (feh/nitrogen/hsetroot...) ne root
        // pixmap badal diya. Live (xwinwrap) wallpaper ka apna damage
        // handler hai, is liye wahan kuch nahi karna. Purana surface
        // destroy karo (purana pixmap free ho chuka hota hai) aur naya
        // load kar ke thumbnail + blur dobara banao.
        if (xwinwrap_win == None) {
          reload_wallpaper();
          changed = 1;
        }
      }

      if (changed) {

        detect_slide_hidden();

        layout_desktop_bar();
        layout_main_grid();

        // Client list ya focus badalne par (jese naya app launch hona)
        // overview ko hamesha sabse upar rakho, warna naya window
        // isko peeche daba deta hai.
        raise_overview();

        need_redraw = 1;
      }

      break;
    }

    case Expose:
      if (ev.xexpose.count == 0)
        draw();
      break;
    case ButtonPress: {
      int hit;
      int g = desktop_box_at(ev.xbutton.x, ev.xbutton.y, &hit);
      if (hit) {
        if (groups[g].id != selected_desktop) {
          set_selected_desktop(groups[g].id);
          layout_main_grid();
          need_redraw = 1;
        }
        break;
      }
      Client *c = client_at(ev.xbutton.x, ev.xbutton.y);
      if (c) {
        dnd_active = 1;
        dnd_moved = 0;
        dnd_client_idx = (int)(c - clients);
        focused_client_idx = dnd_client_idx;
        dnd_press_x = dnd_cur_x = ev.xbutton.x;
        dnd_press_y = dnd_cur_y = ev.xbutton.y;
      }
      break;
    }
    case MotionNotify: {
      if (dnd_active) {
        dnd_cur_x = ev.xmotion.x;
        dnd_cur_y = ev.xmotion.y;
        if (!dnd_moved) {
          int mdx = dnd_cur_x - dnd_press_x;
          int mdy = dnd_cur_y - dnd_press_y;
          if (mdx * mdx + mdy * mdy > DND_THRESHOLD * DND_THRESHOLD)
            dnd_moved = 1;
        }
        need_redraw = 1;
      }
      break;
    }
    case ButtonRelease: {
      if (dnd_active) {
        if (dnd_moved && dnd_client_idx >= 0 && dnd_client_idx < nclients) {
          int hit = 0;
          int g = desktop_box_at(ev.xbutton.x, ev.xbutton.y, &hit);
          if (hit && groups[g].id != clients[dnd_client_idx].desktop) {
            move_client_to_desktop(&clients[dnd_client_idx], groups[g].id);
            // Khali/nayi desktop par drop hone par WM window ko
            // remap/restack kar sakta hai — overview ko wapas upar
            // le aao warna wo app k peeche chhup jata hai.
            raise_overview();
          }
          detect_slide_hidden();
          layout_desktop_bar();
          layout_main_grid();
          need_redraw = 1;
        } else if (dnd_client_idx >= 0 && dnd_client_idx < nclients) {
          close_and_activate(&clients[dnd_client_idx]);
        }
      }
      dnd_active = 0;
      dnd_moved = 0;
      dnd_client_idx = -1;
      break;
    }
    case KeyPress: {
      KeySym ks = XLookupKeysym(&ev.xkey, 0);
      if (ks == XK_Escape || ks == XK_w)
        ov_begin_close();
      else if (ks == XK_Tab) {
        tab_held = 1;
        switch_desktop_by_delta((ev.xkey.state & ShiftMask) ? -1 : 1);
      } else if (tab_held && (ks == XK_Left || ks == XK_Right || ks == XK_Up ||
                              ks == XK_Down)) {
        switch_desktop_by_delta((ks == XK_Right || ks == XK_Down) ? 1 : -1);
      } else if (!(ev.xkey.state & Mod4Mask) && ks == XK_Up) {
        // Deskbar ab TOP par hai: grid mein ho aur upar koi card na mile
        // (pehli row par ho) to deskbar mein "escape" kar jao — warna row
        // k andar hi upar wale card par move ho jao.
        if (focus_area == FOCUS_AREA_DESKBAR || !move_focus(ks))
          focus_area = FOCUS_AREA_DESKBAR;
        need_redraw = 1;
      } else if (!(ev.xkey.state & Mod4Mask) && ks == XK_Down) {
        // Deskbar mein ho to grid mein "enter" kar jao; grid mein ho to
        // neeche wale row k card par move ho jao (agar mojood ho).
        if (focus_area == FOCUS_AREA_DESKBAR) {
          focus_area = FOCUS_AREA_GRID;
          if (focused_client_idx < 0)
            move_focus(ks);
        } else {
          move_focus(ks);
        }
        need_redraw = 1;
      } else if (!(ev.xkey.state & Mod4Mask) &&
                 (ks == XK_Left || ks == XK_Right)) {
        if (focus_area == FOCUS_AREA_DESKBAR) {
          switch_desktop_by_delta(ks == XK_Right ? 1 : -1);
        } else {
          move_focus(ks);
        }
        need_redraw = 1;
      } else if (ks == XK_Return || ks == XK_KP_Enter) {
        if (focus_area == FOCUS_AREA_GRID && focused_client_idx >= 0 &&
            focused_client_idx < nclients) {
          close_and_activate(&clients[focused_client_idx]);
        } else {
          // Ya to focus deskbar mein hai, ya grid mein hai lekin selected
          // workspace khaali hai (koi client focused nahin) — dono
          // suraton mein koi Client nahin milta jise activate() kiya
          // ja sake, is liye WM ko seedha real desktop switch bhejo.
          close_and_switch_desktop(selected_desktop);
        }
      } else if (/*(ev.xkey.state & Mod4Mask) &&*/ ks >= XK_1 && ks <= XK_9) {
        long target_id = (long)(ks - XK_1);
        int found = 0;
        for (int g = 0; g < ngroups; g++) {
          if (groups[g].id == target_id) {
            found = 1;
            break;
          }
        }
        if (found && target_id != selected_desktop) {
          set_selected_desktop(target_id);
          layout_main_grid();
          need_redraw = 1;
        }
      }
      break;
    }

    case KeyRelease: {
      KeySym ks = XLookupKeysym(&ev.xkey, 0);
      if (ks == XK_Tab)
        tab_held = 0;
      break;
    }

    case ConfigureNotify: {

      for (int i = 0; i < nclients; i++) {

        if (clients[i].win != ev.xconfigure.window)
          continue;

        clients[i].real_x = ev.xconfigure.x;
        clients[i].real_y = ev.xconfigure.y;
        clients[i].real_w = ev.xconfigure.width;
        clients[i].real_h = ev.xconfigure.height;
        refresh_client_pixmap(&clients[i]);
        detect_slide_hidden();
        load_stacking_order();
        layout_desktop_bar();
        layout_main_grid();
        raise_overview();
        need_redraw = 1;
        break;
      }

      break;
    }

    case MapNotify: {

      int matched = 0;

      for (int i = 0; i < nclients; i++) {

        if (clients[i].win != ev.xmap.window)
          continue;

        matched = 1;

        refresh_client_pixmap(&clients[i]);

        detect_slide_hidden();
        load_stacking_order();

        layout_desktop_bar();
        layout_main_grid();

        need_redraw = 1;

        break;
      }

      // Window abhi tak clients[] mein tracked nahi (e.g.
      // _NET_CLIENT_LIST property update MapNotify ke baad aaya) —
      // is race ke bawajood overview ko naye window ke peeche mat
      // jaane do.
      raise_overview();
      if (!matched)
        need_redraw = 1;

      break;
    }
    case UnmapNotify: {
      for (int i = 0; i < nclients; i++) {
        if (clients[i].win == ev.xunmap.window) {
          free_thumbnail(&clients[i]);
          load_stacking_order();
          detect_slide_hidden();
          layout_desktop_bar();
          layout_main_grid();
          raise_overview();
          need_redraw = 1;
          break;
        }
      }
      break;
    }
    default:
      if (have_damage && ev.type == damage_evt_base + XDamageNotify) {
        XDamageNotifyEvent *de = (XDamageNotifyEvent *)&ev;
        if (xwinwrap_damage != None && de->damage == xwinwrap_damage) {
          // Live wallpaper (xwinwrap) ne naya frame draw kiya —
          // wallpaper_surf ko dirty mark karo aur thumbnail dobara
          // bana lo taake deskbar boxes mein bhi live update dikhe.
          XDamageSubtract(dpy, xwinwrap_damage, None, None);
          wp_dirty = 1; // asal rebuild draw se pehle, ek hi dafa
          need_redraw = 1;
          if (debug_enabled) {
            static unsigned long wp_dmg_count = 0;
            if (++wp_dmg_count % 60 == 1)
              fprintf(stderr, "[wsoverview] live wallpaper damage #%lu\n",
                      wp_dmg_count);
          }
          break;
        }
        for (int i = 0; i < nclients; i++) {
          if (clients[i].damage == de->damage) {

            XDamageSubtract(dpy, clients[i].damage, None, None);

            refresh_thumbnail(&clients[i]);

            need_redraw = 1;

            break;
          }
        }
      }
      break;
    }

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long elapsed_ms = (now.tv_sec - last_draw_ts.tv_sec) * 1000L +
                      (now.tv_nsec - last_draw_ts.tv_nsec) / 1000000L;
    // Live wallpaper ke damage events lagatar aate hon to XPending kabhi 0
    // nahi hota tha aur draw bhooka reh jata tha; 100ms se zyada na ho.
    if ((need_redraw || any_anim_active()) &&
        (XPending(dpy) == 0 || elapsed_ms >= 100)) {
      long min_interval =
          any_anim_active() ? ANIM_FRAME_INTERVAL_MS : FRAME_INTERVAL_MS;
      if (elapsed_ms >= min_interval) {
        service_live_wallpaper();
        draw();
        need_redraw = any_anim_active() ? 1 : 0;
        last_draw_ts = now;
      } else {
        need_redraw = 1;
      }
    }
  }

  flush_pending_activate();

  cairo_destroy(bcr);
  cairo_surface_destroy(bufsurf);
  if (init_bg_pm != None)
    XFreePixmap(dpy, init_bg_pm);
  cairo_destroy(cr);
  cairo_surface_destroy(csurf);
  for (int i = 0; i < nclients; i++) {
    if (clients[i].icon)
      cairo_surface_destroy(clients[i].icon);
    if (clients[i].thumb_cache)
      cairo_surface_destroy(clients[i].thumb_cache);
    if (clients[i].thumb_surf)
      cairo_surface_destroy(clients[i].thumb_surf);
    if (clients[i].thumb_pixmap)
      XFreePixmap(dpy, clients[i].thumb_pixmap);
    if (clients[i].damage)
      XDamageDestroy(dpy, clients[i].damage);
    if (have_composite)
      XCompositeUnredirectWindow(dpy, clients[i].win,
                                 CompositeRedirectAutomatic);
  }
  if (wallpaper_surf)
    cairo_surface_destroy(wallpaper_surf);
  if (wallpaper_thumb_surf)
    cairo_surface_destroy(wallpaper_thumb_surf);
  if (wallpaper_blur_surf)
    cairo_surface_destroy(wallpaper_blur_surf);
  if (wp_full_surf)
    cairo_surface_destroy(wp_full_surf);
  free_wp_panel();
  if (have_damage && xwinwrap_damage != None)
    XDamageDestroy(dpy, xwinwrap_damage);
  if (have_composite && xwinwrap_win != None)
    XCompositeUnredirectWindow(dpy, xwinwrap_win, CompositeRedirectAutomatic);
  XUngrabKeyboard(dpy, CurrentTime);
  XUngrabPointer(dpy, CurrentTime);
  XDestroyWindow(dpy, overview);
  // Agar koi app explicitly activate nahi hui (Escape/'w' se band kiya),
  // to focus ko wapas usi app par le jao jispar overview khulne se pehle
  // focus tha — mouse cursor jispar ho usko focus mil jaye, ye avoid
  // karne ke liye.
  if (!did_activate && active_window != None) {
    XSetInputFocus(dpy, active_window, RevertToParent, CurrentTime);
    XFlush(dpy);
  }
  release_compositing_manager();
  XCloseDisplay(dpy);
  return 0;
}
