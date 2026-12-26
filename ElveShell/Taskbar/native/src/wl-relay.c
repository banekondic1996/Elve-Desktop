// elve-wl-relay: a Wayland stream relay that lets the NW.js taskbar have a real
// wl_surface input region.
//
// Why this exists
//   Chromium (and so NW.js) owns the taskbar's wl_surface inside its browser process and
//   bundles its own libwayland, and NW.js has no API for wl_surface.set_input_region. A
//   Node addon in the page (renderer) process therefore cannot reach that surface, and there
//   is nothing to hook. What *can* be done is to sit on the connection: NW.js connects to this
//   relay instead of the compositor, the relay forwards every byte (and file descriptor) both
//   ways, understands just enough of the protocol to know which wl_surface is the taskbar, and
//   injects
//       wl_compositor.create_region / wl_region.add / wl_surface.set_input_region
//   for it. The page sends the rectangles over a small control socket (see below).
//
// How a client object id is obtained
//   Object ids are allocated by the client, and the compositor rejects an id that skips ahead,
//   so the relay cannot invent one. It reserves one instead: the first wl_display.delete_id the
//   compositor sends (normally for the wl_callback of the first wl_display.sync) is swallowed.
//   The compositor has released that id; the client never learns that, so it never reuses it.
//   The relay owns it from then on and re-creates a wl_region with it for each update.
//
// Safety rules
//   * Whole messages only: bytes are forwarded per complete message, so injected requests
//     always land on a message boundary.
//   * File descriptors travel with the bytes they arrived with (never later than them).
//   * It never commits a surface that has half-built client state. A surface is "dirty" from the
//     first state request (attach, damage, ...) until the client's own commit; while dirty the
//     relay only injects set_input_region *right before the client's own commit*.
//   * Anything unparsable switches that connection to plain forwarding.
//
// Usage
//   elve-wl-relay --listen NAME --upstream NAME [--ctl PATH] [--title TITLE|*] [--app-id ID] [--debug]
//                 [--keep-opaque] [--force-argb] [--exit-when-idle]
//   NAME is a socket name inside $XDG_RUNTIME_DIR or an absolute path.
//
// Control socket (one command per line, reply "ok ..." or "err ...")
//   region x,y,w,h;x,y,w,h;...   only these rectangles (surface-local logical px) receive input
//   region                        (empty) no input anywhere: the whole window is click-through
//   region all                    input everywhere (removes the region)
//   blur on|off                   blur behind the same rectangles (ext-background-effect-v1 or org_kde_kwin_blur)
//   status                        "ok reserved=ID target=N sessions=N applied=N blur=0|1 blurproto=0|1(kde)|2(ext)"
//   quit
//
// Environment: ELVE_WL_DEBUG=1, ELVE_WL_KEEP_OPAQUE=1, ELVE_WL_FORCE_ARGB=1 act like the flags.

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_FDS 253
#define MAX_SESS 16
#define MAX_CTL 8
#define MAX_RECTS 4096
#define OUT_LIMIT (8u << 20)

// ------------------------------------------------------------------ logging
static int g_debug = 0;
static void logf_(const char *level, const char *fmt, ...) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    fprintf(stderr, "[wl-relay %ld.%03ld %s] ", (long)ts.tv_sec % 100000, ts.tv_nsec / 1000000, level);
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
}
#define LOG(...)  logf_("info", __VA_ARGS__)
#define WARN(...) logf_("warn", __VA_ARGS__)
#define DBG(...)  do { if (g_debug) logf_("dbg", __VA_ARGS__); } while (0)

// ------------------------------------------------------------------ config
static struct {
    char listen_path[256], upstream_path[256], ctl_path[256], title[128], app_id[128];
    int fix_opaque, force_argb, exit_when_idle;
} cfg = { "", "", "", "top", "", 1, 0, 0 };
static int g_drop;               // handle_c2s: do not forward the current message
static uint32_t g_post_tl;       // handle_c2s: after forwarding, send set_app_id for this toplevel

static int resolve_path(char *out, size_t n, const char *name) {
    if (name[0] == '/') { if (strlen(name) >= n) return -1; strcpy(out, name); return 0; }
    const char *dir = getenv("XDG_RUNTIME_DIR");
    if (!dir || !*dir) return -1;
    if (snprintf(out, n, "%s/%s", dir, name) >= (int)n) return -1;
    return 0;
}

// ------------------------------------------------------------------ byte buffer
struct buf { uint8_t *d; size_t len, cap; };
static int buf_reserve(struct buf *b, size_t extra) {
    if (b->len + extra <= b->cap) return 0;
    size_t cap = b->cap ? b->cap : 4096;
    while (cap < b->len + extra) cap *= 2;
    uint8_t *n = realloc(b->d, cap);
    if (!n) return -1;
    b->d = n; b->cap = cap; return 0;
}
static int buf_add(struct buf *b, const void *p, size_t n) {
    if (buf_reserve(b, n)) return -1;
    memcpy(b->d + b->len, p, n); b->len += n; return 0;
}
static void buf_drop_front(struct buf *b, size_t n) {
    if (n >= b->len) { b->len = 0; return; }
    memmove(b->d, b->d + n, b->len - n); b->len -= n;
}

// ------------------------------------------------------------------ protocol model
enum kind {
    K_NONE = 0, K_DISPLAY, K_REGISTRY, K_COMPOSITOR, K_SHM, K_SHM_POOL, K_SUBCOMP, K_XDG_WM,
    K_SURFACE, K_SUBSURFACE, K_XDG_SURFACE, K_TOPLEVEL, K_RESERVED, K_OTHER
};

struct surf {
    uint32_t id;
    int dead, has_buffer, dirty, need;      // need: our region must be (re)applied
    uint32_t parent;                        // parent surface id (subsurface) or 0
    int sub_x, sub_y;
    int is_toplevel, toplevel_live;
    char title[128];
};

struct obj { uint8_t kind; struct surf *surf; uint32_t aux; };

struct dir {
    int from, to;
    struct buf in, out;
    int in_fds[MAX_FDS]; int n_in_fds;
    int out_fds[MAX_FDS]; int n_out_fds;
    int eof;
};

struct sess {
    int used, raw;
    struct dir c2s, s2c;                    // client -> server, server -> client
    struct obj *objs; size_t nobjs;
    uint32_t compositor, reserved;
    uint32_t registry;                      // wl_registry object id
    uint32_t spare[2];                      // reserved ids: [0] blur manager, [1] blur object
    uint32_t glob_ext, glob_kde;            // registry names of ext_background_effect_manager_v1 / org_kde_kwin_blur_manager
    unsigned blur_gen; int blur_pending, blur_bound, blur_ext, blur_live, blur_set; uint32_t blur_surf;
    int reserve_wanted;
    int n_applied;
};

struct rect { int x, y, w, h; };
static struct { int mode; struct rect r[MAX_RECTS]; int n; unsigned long seq; } g_region = { 2, {{0}}, 0, 0 };
// mode: 0 = rectangles (n may be 0 = block everything), 1 = all (no restriction), 2 = never set (leave client's own)

static unsigned g_gen = 1;        // bumped whenever the region or the blur switch changes
static int g_blur = 0;            // blur behind the input region (KWin)
static struct sess g_sess[MAX_SESS];
static int g_listen = -1, g_ctl_listen = -1;
static int g_ctl[MAX_CTL]; static char g_ctl_buf[MAX_CTL][1024]; static size_t g_ctl_len[MAX_CTL];
static volatile sig_atomic_t g_quit = 0;
static unsigned long g_ever_sessions = 0;

static struct obj *obj_at(struct sess *s, uint32_t id, int create) {
    if (id == 0 || id >= 0x00400000u) return NULL;
    if (id >= s->nobjs) {
        if (!create) return NULL;
        size_t n = s->nobjs ? s->nobjs : 1024;
        while (n <= id) n *= 2;
        struct obj *o = realloc(s->objs, n * sizeof *o);
        if (!o) return NULL;
        memset(o + s->nobjs, 0, (n - s->nobjs) * sizeof *o);
        s->objs = o; s->nobjs = n;
    }
    return &s->objs[id];
}
static void obj_clear(struct sess *s, uint32_t id) {
    struct obj *o = obj_at(s, id, 0);
    if (!o) return;
    if (o->surf) { free(o->surf); }
    memset(o, 0, sizeof *o);
}
static void obj_set(struct sess *s, uint32_t id, enum kind k, uint32_t aux) {
    struct obj *o = obj_at(s, id, 1);
    if (!o) return;
    if (o->surf && k != K_SURFACE) { free(o->surf); o->surf = NULL; }
    o->kind = k; o->aux = aux;
}
static struct surf *surf_of(struct sess *s, uint32_t id) {
    struct obj *o = obj_at(s, id, 0);
    return (o && o->kind == K_SURFACE) ? o->surf : NULL;
}

static struct surf *surf_root(struct sess *s, struct surf *x) {
    for (int depth = 0; x && x->parent && depth < 16; depth++) {
        struct surf *p = surf_of(s, x->parent);
        if (!p) return NULL;
        x = p;
    }
    return x;
}

// ------------------------------------------------------------------ message building
static void put_msg(struct buf *b, uint32_t id, uint16_t op, const uint32_t *args, int n) {
    uint32_t hdr[2] = { id, ((uint32_t)(8 + 4 * n) << 16) | op };
    buf_add(b, hdr, 8);
    if (n) buf_add(b, args, 4 * n);
}

// ------------------------------------------------------------------ target selection
static int count_live_toplevels(struct sess *s, int *any_match) {
    int n = 0; *any_match = 0;
    for (size_t i = 1; i < s->nobjs; i++) {
        struct obj *o = &s->objs[i];
        if (o->kind != K_SURFACE || !o->surf) continue;
        struct surf *x = o->surf;
        if (x->dead || !x->is_toplevel || !x->toplevel_live) continue;
        n++;
        if (!strcmp(cfg.title, "*") || !strcmp(x->title, cfg.title)) *any_match = 1;
    }
    return n;
}

// Is `x` (a root surface) the surface that should carry the input region?
static int is_target_root(struct sess *s, struct surf *x) {
    if (!x || x->dead || !x->is_toplevel || !x->toplevel_live || !x->has_buffer) return 0;
    if (!strcmp(cfg.title, "*") || !strcmp(x->title, cfg.title)) return 1;
    // Title never matched (NW.js appends or drops text sometimes): a lone toplevel is the shell.
    int any; int n = count_live_toplevels(s, &any);
    return n == 1 && !any;
}

static int is_target_surface(struct sess *s, struct surf *x) {
    struct surf *root = surf_root(s, x);
    return root && is_target_root(s, root);
}

// ------------------------------------------------------------------ injection
static void inject_blur(struct sess *s, struct surf *x, uint32_t region);
// Appends set_input_region for surface `x` (and optionally a commit) to the client->server stream.
static void inject_region(struct sess *s, struct surf *x, int commit_now) {
    if (!s->reserved || !s->compositor || g_region.mode == 2) return;
    struct dir *d = &s->c2s;
    uint32_t X = s->reserved;
    if (g_region.mode == 1) {
        uint32_t a[1] = { 0 };
        put_msg(&d->out, x->id, 5, a, 1);                       // set_input_region(NULL): infinite
        if (g_blur || s->blur_set) {                            // blur nothing while the region is unrestricted
            uint32_t r[1] = { X }; put_msg(&d->out, s->compositor, 1, r, 1);
            inject_blur(s, x, g_blur ? X : 0);
            put_msg(&d->out, X, 0, NULL, 0);
        }
    } else {
        int ox = 0, oy = 0;
        for (struct surf *p = x; p && p->parent; p = surf_of(s, p->parent)) { ox += p->sub_x; oy += p->sub_y; }
        uint32_t a[4];
        a[0] = X; put_msg(&d->out, s->compositor, 1, a, 1);     // wl_compositor.create_region
        for (int i = 0; i < g_region.n; i++) {
            a[0] = (uint32_t)(g_region.r[i].x - ox); a[1] = (uint32_t)(g_region.r[i].y - oy);
            a[2] = (uint32_t)g_region.r[i].w;        a[3] = (uint32_t)g_region.r[i].h;
            put_msg(&d->out, X, 1, a, 4);                       // wl_region.add
        }
        a[0] = X; put_msg(&d->out, x->id, 5, a, 1);             // wl_surface.set_input_region
        inject_blur(s, x, g_blur ? X : 0);                      // same rectangles for the blur
        put_msg(&d->out, X, 0, NULL, 0);                        // wl_region.destroy (compositor sends delete_id; swallowed)
    }
    if (commit_now) put_msg(&d->out, x->id, 6, NULL, 0);        // wl_surface.commit
    x->need = 0;
    s->n_applied++;
    DBG("injected input region on surface %u (%s, %d rects%s)", x->id,
        g_region.mode == 1 ? "all" : "rects", g_region.mode == 1 ? 0 : g_region.n, commit_now ? ", commit" : ", with client commit");
}

static void flush_dir(struct dir *d);

// ------------------------------------------------------------------ KWin blur
// Blur uses the same rectangles as the input region. KWin 6.7+ exposes ext_background_effect_v1,
// older versions org_kde_kwin_blur. Objects live in ids the relay reserved from freed client ids.
static void put_str_msg_bind(struct buf *b, uint32_t reg, uint32_t name, const char *iface, uint32_t version, uint32_t nid) {
    uint32_t len = (uint32_t)strlen(iface) + 1, pw = (len + 3) / 4, m[48] = {0};
    m[0] = reg; m[1] = ((uint32_t)(8 + 4 + 4 + pw * 4 + 8) << 16) | 0;
    m[2] = name; m[3] = len; memcpy(&m[4], iface, len);
    m[4 + pw] = version; m[5 + pw] = nid;
    buf_add(b, m, 8 + 4 + 4 + pw * 4 + 8);
}

// Older KWin (org_kde_kwin_blur) re-blurs only what gets repainted: damage the rectangles when the
// blur region changes, so the new area is painted blurred right away.
static void damage_region_rects(struct sess *s, struct surf *x) {
    uint32_t a[4];
    for (int i = 0; i < g_region.n; i++) {
        a[0] = (uint32_t)g_region.r[i].x; a[1] = (uint32_t)g_region.r[i].y;
        a[2] = (uint32_t)g_region.r[i].w; a[3] = (uint32_t)g_region.r[i].h;
        put_msg(&s->c2s.out, x->id, 2, a, 4);                   // wl_surface.damage (surface-local)
    }
}

// `region`: id of a live wl_region holding the rectangles, or 0 to clear the blur.
static void inject_blur(struct sess *s, struct surf *x, uint32_t region) {
    if (!s->spare[0] || !s->spare[1] || !s->registry || x->parent) return;
    int ext = s->glob_ext != 0;
    if (!ext && !s->glob_kde) return;
    struct dir *d = &s->c2s;
    uint32_t a[2];
    if (g_blur && region) {
        // Blur state lives in the compositor: re-sending it with every client frame only makes KWin
        // invalidate its blur cache. Send it when the rectangles changed.
        if (s->blur_set && s->blur_live && s->blur_gen == g_gen && s->blur_surf == x->id) return;
        if (!s->blur_bound) {
            put_str_msg_bind(&d->out, s->registry, ext ? s->glob_ext : s->glob_kde,
                             ext ? "ext_background_effect_manager_v1" : "org_kde_kwin_blur_manager", 1, s->spare[0]);
            s->blur_bound = 1; s->blur_ext = ext;
        }
        if (!s->blur_live) {
            if (s->blur_surf && s->blur_surf != x->id) return;
            a[0] = s->spare[1]; a[1] = x->id;
            put_msg(&d->out, s->spare[0], ext ? 1 : 0, a, 2);        // get_background_effect / create
            s->blur_live = 1; s->blur_surf = x->id;
        }
        a[0] = region;
        put_msg(&d->out, s->spare[1], 1, a, 1);                       // set_blur_region / set_region
        if (!ext) { put_msg(&d->out, s->spare[1], 0, NULL, 0); damage_region_rects(s, x); }   // org_kde_kwin_blur.commit + repaint
        s->blur_set = 1; s->blur_pending = 0; s->blur_gen = g_gen;
        DBG("blur region applied on surface %u (%s)", x->id, ext ? "ext-background-effect" : "kde-blur");
    } else if (s->blur_set && s->blur_live && s->blur_surf == x->id) {
        if (ext) { a[0] = 0; put_msg(&d->out, s->spare[1], 1, a, 1); }   // set_blur_region(NULL)
        else { put_msg(&d->out, s->spare[1], 2, NULL, 0); s->blur_live = 0; damage_region_rects(s, x); } // org_kde_kwin_blur.release
        s->blur_set = 0;
        DBG("blur removed from surface %u", x->id);
    }
}

// Marks all surfaces of target toplevels as needing the region and applies it right away where that
// is safe (clean surfaces). Dirty ones are handled before the client's own next commit.
static void apply_all(struct sess *s) {
    if (!s->used || s->raw || !s->reserved) return;
    // Parents last: a synchronized subsurface only takes effect with its parent's commit.
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 1; i < s->nobjs; i++) {
            struct obj *o = &s->objs[i];
            if (o->kind != K_SURFACE || !o->surf) continue;
            struct surf *x = o->surf;
            if (x->dead || !is_target_surface(s, x)) continue;
            if ((pass == 0) != (x->parent != 0)) continue;
            x->need = 1;
            if (!x->dirty && x->has_buffer) inject_region(s, x, 1);
        }
    }
    flush_dir(&s->c2s);
}

// ------------------------------------------------------------------ message handlers
static void handle_c2s(struct sess *s, uint32_t id, uint16_t op, uint32_t *w, uint32_t size) {
    struct obj *o = obj_at(s, id, 0);
    enum kind k = id == 1 ? K_DISPLAY : (o ? o->kind : K_NONE);
    uint32_t words = size / 4;
    switch (k) {
    case K_DISPLAY:
        if (op == 1 && words >= 3) { obj_set(s, w[2], K_REGISTRY, 0); s->registry = w[2]; }       // get_registry
        break;
    case K_REGISTRY:
        if (op == 0 && words >= 6) {                                       // bind(name, iface, version, id)
            uint32_t len = w[3];
            if (len == 0 || len > 128 || 4 + (len + 3) / 4 + 2 > words) break;
            const char *iface = (const char *)&w[4];
            if (iface[len - 1] != '\0') break;
            uint32_t nid = w[4 + (len + 3) / 4 + 1];
            enum kind nk = K_OTHER;
            if (!strcmp(iface, "wl_compositor")) { nk = K_COMPOSITOR; if (!s->compositor) s->compositor = nid; }
            else if (!strcmp(iface, "wl_shm")) nk = K_SHM;
            else if (!strcmp(iface, "wl_subcompositor")) nk = K_SUBCOMP;
            else if (!strcmp(iface, "xdg_wm_base")) nk = K_XDG_WM;
            obj_set(s, nid, nk, 0);
            DBG("bound %s as object %u", iface, nid);
        }
        break;
    case K_COMPOSITOR:
        if (op == 0 && words >= 3) {                                       // create_surface
            obj_set(s, w[2], K_SURFACE, 0);
            struct obj *n = obj_at(s, w[2], 0);
            if (n) { n->surf = calloc(1, sizeof(struct surf)); if (n->surf) n->surf->id = w[2]; }
        } else if (op == 1 && words >= 3) obj_set(s, w[2], K_OTHER, 0);    // create_region
        break;
    case K_SUBCOMP:
        if (op == 1 && words >= 5) {                                       // get_subsurface(id, surface, parent)
            obj_set(s, w[2], K_SUBSURFACE, w[3]);
            struct surf *c = surf_of(s, w[3]);
            if (c) { c->parent = w[4]; c->sub_x = c->sub_y = 0; }
        }
        break;
    case K_SUBSURFACE:
        if (op == 0 && o) { struct surf *c = surf_of(s, o->aux); if (c) c->parent = 0; }
        else if (op == 1 && words >= 4 && o) {                             // set_position
            struct surf *c = surf_of(s, o->aux);
            if (c) { c->sub_x = (int32_t)w[2]; c->sub_y = (int32_t)w[3]; c->need = 1; }
        }
        break;
    case K_XDG_WM:
        if (op == 2 && words >= 4) obj_set(s, w[2], K_XDG_SURFACE, w[3]);  // get_xdg_surface(id, surface)
        break;
    case K_XDG_SURFACE:
        if (op == 1 && words >= 3 && o) {                                  // get_toplevel
            obj_set(s, w[2], K_TOPLEVEL, o->aux);
            struct surf *x = surf_of(s, o->aux);
            if (x) { x->is_toplevel = 1; x->toplevel_live = 1; }
            if (cfg.app_id[0]) g_post_tl = w[2];
        }
        break;
    case K_TOPLEVEL:
        if (op == 0 && o) { struct surf *x = surf_of(s, o->aux); if (x) x->toplevel_live = 0; }
        else if (op == 3 && cfg.app_id[0]) g_drop = 1;                     // set_app_id: replaced by --app-id
        else if (op == 2 && words >= 3 && o) {                             // set_title
            struct surf *x = surf_of(s, o->aux);
            uint32_t len = w[2];
            if (x && len > 0 && len <= 4096 && 3 + (len + 3) / 4 <= words) {
                size_t n = len - 1 < sizeof x->title - 1 ? len - 1 : sizeof x->title - 1;
                memcpy(x->title, &w[3], n); x->title[n] = 0;
                DBG("toplevel surface %u title \"%s\"", x->id, x->title);
                x->need = 1;
            }
        }
        break;
    case K_SHM:
        if (op == 0 && words >= 3) obj_set(s, w[2], K_SHM_POOL, 0);        // create_pool(id, fd, size)
        break;
    case K_SHM_POOL:
        if (op == 0 && words >= 8) {                                       // create_buffer(id,off,w,h,stride,format)
            if (g_debug && w[7] <= 1) DBG("shm buffer %ux%u format %s", w[4], w[5], w[7] ? "XRGB8888" : "ARGB8888");
            if (cfg.force_argb && w[7] == 1) w[7] = 0;
        }
        break;
    case K_SURFACE: {
        struct surf *x = o ? o->surf : NULL;
        if (!x) break;
        switch (op) {
        case 0: x->dead = 1; if (x->is_toplevel) x->toplevel_live = 0; break;     // destroy
        case 1: if (words >= 3 && w[2]) x->has_buffer = 1; x->dirty = 1; break;    // attach
        case 3: x->dirty = 1; if (words >= 3) obj_set(s, w[2], K_OTHER, 0); break; // frame(callback)
        case 2: case 7: case 8: case 9: case 10: x->dirty = 1; break;
        case 4:                                                                   // set_opaque_region
            x->dirty = 1;
            if (words >= 3 && w[2]) {
                DBG("surface %u: client set an opaque region%s", x->id, cfg.fix_opaque ? " (removed)" : "");
                if (cfg.fix_opaque) w[2] = 0;
            }
            break;
        case 5:                                                                   // set_input_region by the client
            x->dirty = 1;
            if (is_target_surface(s, x) || x->parent || x->is_toplevel) x->need = 1;
            break;
        case 6:                                                                   // commit
            if (x->need && s->reserved && is_target_surface(s, x) && g_region.mode != 2)
                inject_region(s, x, 0);                                           // lands just before the client's commit
            x->dirty = 0;
            break;
        }
        break;
    }
    default: break;
    }
}

static void handle_s2c_forwarded(struct sess *s, uint32_t id, uint16_t op, uint32_t *w, uint32_t size) {
    if (id == s->registry && id && op == 0 && size >= 20) {               // wl_registry.global(name, interface, version)
        uint32_t len = w[3];
        if (len > 0 && len <= 128 && 4 + (len + 3) / 4 + 1 <= size / 4) {
            const char *iface = (const char *)&w[4];
            if (iface[len - 1] == '\0') {
                if (!strcmp(iface, "ext_background_effect_manager_v1")) s->glob_ext = w[2];
                else if (!strcmp(iface, "org_kde_kwin_blur_manager")) s->glob_kde = w[2];
            }
        }
    }
    if (id == 1 && op == 0 && size >= 20) {                               // wl_display.error(object, code, message)
        uint32_t len = w[4];
        char msg[200] = "";
        if (len > 0 && len < sizeof msg && 5 + (len + 3) / 4 <= size / 4) { memcpy(msg, &w[5], len); msg[len - 1] = 0; }
        WARN("compositor reported a protocol error on object %u (code %u): %s", w[2], w[3], msg);
    }
}

// ------------------------------------------------------------------ direction processing
static void move_fds(struct dir *d) {
    // fds received with a chunk go out with the first bytes written after them
    for (int i = 0; i < d->n_in_fds && d->n_out_fds < MAX_FDS; i++) d->out_fds[d->n_out_fds++] = d->in_fds[i];
    d->n_in_fds = 0;
}

static void process_c2s(struct sess *s) {
    struct dir *d = &s->c2s;
    size_t pos = 0;
    int produced = 0;
    while (d->in.len - pos >= 8) {
        uint32_t *w = (uint32_t *)(d->in.d + pos);
        uint32_t id = w[0], size = w[1] >> 16; uint16_t op = w[1] & 0xffff;
        if (size < 8 || (size & 3)) {
            WARN("malformed client message (size %u): forwarding unparsed from now on", size);
            s->raw = 1; break;
        }
        if (d->in.len - pos < size) break;
        g_drop = 0; g_post_tl = 0;
        if (!s->raw) handle_c2s(s, id, op, w, size);
        if (!g_drop && buf_add(&d->out, d->in.d + pos, size)) { s->raw = 1; break; }
        if (g_post_tl) {                                                   // xdg_toplevel.set_app_id(--app-id)
            uint32_t len = (uint32_t)strlen(cfg.app_id) + 1, pw = (len + 3) / 4, m[3 + 32] = {0};
            m[0] = g_post_tl; m[1] = ((12 + pw * 4) << 16) | 3; m[2] = len;
            memcpy(&m[3], cfg.app_id, len);
            buf_add(&d->out, m, 12 + pw * 4);
        }
        pos += size;
        produced = 1;
    }
    if (s->raw) {                                                          // plain forwarding
        buf_add(&d->out, d->in.d + pos, d->in.len - pos);
        pos = d->in.len; produced = 1;
    }
    buf_drop_front(&d->in, pos);
    if (produced) move_fds(d);
}

static void process_s2c(struct sess *s) {
    struct dir *d = &s->s2c;
    size_t pos = 0;
    int produced = 0;
    while (d->in.len - pos >= 8) {
        uint32_t *w = (uint32_t *)(d->in.d + pos);
        uint32_t id = w[0], size = w[1] >> 16; uint16_t op = w[1] & 0xffff;
        if (size < 8 || (size & 3)) { WARN("malformed server message (size %u): forwarding unparsed", size); s->raw = 1; break; }
        if (d->in.len - pos < size) break;
        if (!s->raw && id == 1 && op == 1 && size == 12) {                 // wl_display.delete_id
            uint32_t gone = w[2];
            if (s->reserved && gone == s->reserved) { pos += size; continue; }          // ours: swallow
            if (gone && (gone == s->spare[0] || gone == s->spare[1])) { pos += size; continue; }
            if (s->reserved && s->reserve_wanted && (!s->spare[0] || !s->spare[1])) {
                struct obj *o = obj_at(s, gone, 0);
                if (!o || o->kind != K_SURFACE) {
                    s->spare[s->spare[0] ? 1 : 0] = gone;
                    obj_set(s, gone, K_RESERVED, 0);
                    LOG("reserved object id %u for blur", gone);
                    pos += size; continue;
                }
            }
            if (!s->reserved && s->reserve_wanted && g_region.mode != 3) {
                struct obj *o = obj_at(s, gone, 0);
                if (!o || o->kind != K_SURFACE) {
                    s->reserved = gone;
                    obj_set(s, gone, K_RESERVED, 0);
                    LOG("reserved object id %u for input-region injection", gone);
                    pos += size;
                    continue;                                              // swallowed: the client keeps it forever
                }
            }
            obj_clear(s, gone);
        } else if (!s->raw) {
            if (id && (id == s->spare[0] || id == s->spare[1])) { pos += size; continue; }   // events of our own blur objects
            handle_s2c_forwarded(s, id, op, w, size);
        }
        if (buf_add(&d->out, d->in.d + pos, size)) { s->raw = 1; break; }
        pos += size;
        produced = 1;
    }
    if (s->raw) { buf_add(&d->out, d->in.d + pos, d->in.len - pos); pos = d->in.len; produced = 1; }
    buf_drop_front(&d->in, pos);
    if (produced) move_fds(d);
}

// ------------------------------------------------------------------ socket i/o
static void close_fds(int *fds, int *n) { for (int i = 0; i < *n; i++) close(fds[i]); *n = 0; }

// Reads what is available. Returns 0, or -1 on EOF/error.
static int read_dir(struct dir *d) {
    if (buf_reserve(&d->in, 65536)) return -1;
    char cbuf[CMSG_SPACE(sizeof(int) * 64)];
    struct iovec iov = { d->in.d + d->in.len, 65536 };
    struct msghdr m = { 0 };
    m.msg_iov = &iov; m.msg_iovlen = 1; m.msg_control = cbuf; m.msg_controllen = sizeof cbuf;
    ssize_t n = recvmsg(d->from, &m, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
    if (n < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
    if (n == 0) return -1;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
        int cnt = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        int *fds = (int *)CMSG_DATA(c);
        for (int i = 0; i < cnt; i++) {
            if (d->n_in_fds < MAX_FDS) d->in_fds[d->n_in_fds++] = fds[i]; else close(fds[i]);
        }
    }
    d->in.len += (size_t)n;
    return 0;
}

static void flush_dir(struct dir *d) {
    while (d->out.len) {
        char cbuf[CMSG_SPACE(sizeof(int) * MAX_FDS)];
        struct iovec iov = { d->out.d, d->out.len > 65536 ? 65536 : d->out.len };
        struct msghdr m = { 0 };
        m.msg_iov = &iov; m.msg_iovlen = 1;
        if (d->n_out_fds) {
            m.msg_control = cbuf; m.msg_controllen = CMSG_SPACE(sizeof(int) * d->n_out_fds);
            struct cmsghdr *c = CMSG_FIRSTHDR(&m);
            c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int) * d->n_out_fds);
            memcpy(CMSG_DATA(c), d->out_fds, sizeof(int) * d->n_out_fds);
        }
        ssize_t n = sendmsg(d->to, &m, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n < 0) { if (errno == EINTR) continue; if (errno == EAGAIN) return; d->eof = 1; return; }
        if (d->n_out_fds) close_fds(d->out_fds, &d->n_out_fds);          // delivered with the first byte
        buf_drop_front(&d->out, (size_t)n);
    }
}

static int set_nonblock(int fd) {
    int f = fcntl(fd, F_GETFL);
    return f < 0 ? -1 : fcntl(fd, F_SETFL, f | O_NONBLOCK);
}

static int connect_upstream(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (strlen(cfg.upstream_path) >= sizeof a.sun_path) { close(fd); return -1; }
    strcpy(a.sun_path, cfg.upstream_path);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) { close(fd); return -1; }
    set_nonblock(fd);
    return fd;
}

static void sess_free(struct sess *s) {
    if (!s->used) return;
    close(s->c2s.from); close(s->s2c.from);
    close_fds(s->c2s.in_fds, &s->c2s.n_in_fds); close_fds(s->c2s.out_fds, &s->c2s.n_out_fds);
    close_fds(s->s2c.in_fds, &s->s2c.n_in_fds); close_fds(s->s2c.out_fds, &s->s2c.n_out_fds);
    free(s->c2s.in.d); free(s->c2s.out.d); free(s->s2c.in.d); free(s->s2c.out.d);
    for (size_t i = 0; i < s->nobjs; i++) if (s->objs[i].surf) free(s->objs[i].surf);
    free(s->objs);
    memset(s, 0, sizeof *s);
}

static void accept_client(void) {
    int cfd = accept4(g_listen, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (cfd < 0) return;
    struct sess *s = NULL;
    for (int i = 0; i < MAX_SESS; i++) if (!g_sess[i].used) { s = &g_sess[i]; break; }
    int sfd = s ? connect_upstream() : -1;
    if (!s || sfd < 0) { WARN(s ? "cannot reach the compositor at %s" : "too many clients", cfg.upstream_path); close(cfd); return; }
    memset(s, 0, sizeof *s);
    s->used = 1; s->reserve_wanted = 1;
    // c2s: read client, write server.  s2c: read server, write client.
    s->c2s.from = cfd; s->c2s.to = sfd;
    s->s2c.from = sfd; s->s2c.to = cfd;
    obj_set(s, 1, K_DISPLAY, 0);
    g_ever_sessions++;
    LOG("client connected");
}

// ------------------------------------------------------------------ control socket
static int parse_region(const char *spec) {
    // "x,y,w,h;x,y,w,h" -> g_region.r ; returns rect count or -1
    int n = 0;
    const char *p = spec;
    while (*p) {
        while (*p == ' ' || *p == ';') p++;
        if (!*p) break;
        int x, y, w, h, used = 0;
        if (sscanf(p, "%d,%d,%d,%d%n", &x, &y, &w, &h, &used) != 4) return -1;
        p += used;
        if (w > 0 && h > 0 && n < MAX_RECTS) { g_region.r[n].x = x; g_region.r[n].y = y; g_region.r[n].w = w; g_region.r[n].h = h; n++; }
    }
    return n;
}

static int region_equal(const struct rect *old, int on, int mode_old, int mode_new, int n) {
    return mode_old == mode_new && on == n && (mode_new != 0 || !memcmp(old, g_region.r, (size_t)n * sizeof(struct rect)));
}

static void ctl_reply(int fd, const char *fmt, ...) {
    char b[256]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (n > 0) { ssize_t r = send(fd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT); (void)r; }
}

static void ctl_command(int fd, char *line) {
    if (!strncmp(line, "region", 6) && (line[6] == 0 || line[6] == ' ')) {
        g_gen++;
        const char *arg = line + 6; while (*arg == ' ') arg++;
        static struct rect old[MAX_RECTS]; int old_n = g_region.n, old_mode = g_region.mode;
        memcpy(old, g_region.r, sizeof(struct rect) * (size_t)(old_n > 0 ? old_n : 0));
        int mode, n = 0;
        if (!strcmp(arg, "all")) mode = 1;
        else { n = parse_region(arg); if (n < 0) { ctl_reply(fd, "err bad region\n"); return; } mode = 0; }
        g_region.mode = mode; g_region.n = n;
        if (region_equal(old, old_n, old_mode, mode, n)) { ctl_reply(fd, "ok unchanged\n"); return; }
        g_region.seq++;
        for (int i = 0; i < MAX_SESS; i++) apply_all(&g_sess[i]);
        ctl_reply(fd, "ok\n");
    } else if (!strncmp(line, "blur", 4) && (line[4] == 0 || line[4] == ' ')) {
        const char *arg = line + 4; while (*arg == ' ') arg++;
        int on = !strcmp(arg, "on") || !strcmp(arg, "1");
        if (on == g_blur) { ctl_reply(fd, "ok unchanged\n"); return; }
        g_blur = on; g_gen++;
        for (int i = 0; i < MAX_SESS; i++) { g_sess[i].blur_pending = on; apply_all(&g_sess[i]); }
        ctl_reply(fd, "ok\n");
    } else if (!strcmp(line, "status")) {
        int sessions = 0, targets = 0, applied = 0; uint32_t res = 0;
        for (int i = 0; i < MAX_SESS; i++) {
            struct sess *s = &g_sess[i]; if (!s->used) continue;
            sessions++; if (s->reserved) res = s->reserved; applied += s->n_applied;
            for (size_t j = 1; j < s->nobjs; j++)
                if (s->objs[j].kind == K_SURFACE && s->objs[j].surf && !s->objs[j].surf->dead && !s->objs[j].surf->parent
                    && is_target_root(s, s->objs[j].surf)) targets++;
        }
        int bk = 0, bids = 0, blive = 0, bset = 0;
        for (int i = 0; i < MAX_SESS; i++) if (g_sess[i].used) {
            if (g_sess[i].glob_ext || g_sess[i].glob_kde) bk = g_sess[i].glob_ext ? 2 : 1;
            if (g_sess[i].spare[0] && g_sess[i].spare[1]) bids = 1;
            blive |= g_sess[i].blur_live; bset |= g_sess[i].blur_set;
        }
        ctl_reply(fd, "ok reserved=%u target=%d sessions=%d applied=%d blur=%d blurproto=%d blurids=%d blurlive=%d blurset=%d\n", res, targets, sessions, applied, g_blur, bk, bids, blive, bset);
    } else if (!strcmp(line, "quit")) {
        g_quit = 1; ctl_reply(fd, "ok\n");
    } else ctl_reply(fd, "err unknown command\n");
}

static void ctl_close(int i) { close(g_ctl[i]); g_ctl[i] = -1; g_ctl_len[i] = 0; }

static void ctl_read(int i) {
    ssize_t n = recv(g_ctl[i], g_ctl_buf[i] + g_ctl_len[i], sizeof g_ctl_buf[i] - g_ctl_len[i] - 1, MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { ctl_close(i); return; }
    if (n < 0) return;
    g_ctl_len[i] += (size_t)n;
    for (;;) {
        char *nl = memchr(g_ctl_buf[i], '\n', g_ctl_len[i]);
        if (!nl) break;
        *nl = 0;
        char line[1024]; strncpy(line, g_ctl_buf[i], sizeof line - 1); line[sizeof line - 1] = 0;
        size_t used = (size_t)(nl - g_ctl_buf[i]) + 1;
        memmove(g_ctl_buf[i], g_ctl_buf[i] + used, g_ctl_len[i] - used); g_ctl_len[i] -= used;
        size_t L = strlen(line); while (L && (line[L - 1] == '\r' || line[L - 1] == ' ')) line[--L] = 0;
        if (L) ctl_command(g_ctl[i], line);
    }
    if (g_ctl_len[i] >= sizeof g_ctl_buf[i] - 1) ctl_close(i);               // line too long
}

// ------------------------------------------------------------------ listeners
static int make_listener(const char *path) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (strlen(path) >= sizeof a.sun_path) { close(fd); errno = ENAMETOOLONG; return -1; }
    strcpy(a.sun_path, path);
    unlink(path);
    mode_t old = umask(0177);
    int r = bind(fd, (struct sockaddr *)&a, sizeof a);
    umask(old);
    if (r < 0 || listen(fd, 8) < 0) { close(fd); return -1; }
    return fd;
}

static void on_signal(int sig) { (void)sig; g_quit = 1; }

static void usage(void) {
    fprintf(stderr, "usage: elve-wl-relay --listen NAME --upstream NAME [--ctl PATH] [--title TITLE|*] [--app-id ID] [--debug]\n"
                    "                     [--keep-opaque] [--force-argb] [--exit-when-idle]\n");
}

int main(int argc, char **argv) {
    const char *listen_name = NULL, *upstream_name = NULL, *ctl_name = NULL;
    if (getenv("ELVE_WL_DEBUG") && *getenv("ELVE_WL_DEBUG") == '1') g_debug = 1;
    if (getenv("ELVE_WL_KEEP_OPAQUE") && *getenv("ELVE_WL_KEEP_OPAQUE") == '1') cfg.fix_opaque = 0;
    if (getenv("ELVE_WL_FORCE_ARGB") && *getenv("ELVE_WL_FORCE_ARGB") == '1') cfg.force_argb = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--listen") && i + 1 < argc) listen_name = argv[++i];
        else if (!strcmp(argv[i], "--upstream") && i + 1 < argc) upstream_name = argv[++i];
        else if (!strcmp(argv[i], "--ctl") && i + 1 < argc) ctl_name = argv[++i];
        else if (!strcmp(argv[i], "--title") && i + 1 < argc) { strncpy(cfg.title, argv[++i], sizeof cfg.title - 1); }
        else if (!strcmp(argv[i], "--app-id") && i + 1 < argc) { strncpy(cfg.app_id, argv[++i], 100); }
        else if (!strcmp(argv[i], "--debug")) g_debug = 1;
        else if (!strcmp(argv[i], "--keep-opaque")) cfg.fix_opaque = 0;
        else if (!strcmp(argv[i], "--force-argb")) cfg.force_argb = 1;
        else if (!strcmp(argv[i], "--exit-when-idle")) cfg.exit_when_idle = 1;
        else { usage(); return 2; }
    }
    if (!listen_name || !upstream_name) { usage(); return 2; }
    if (resolve_path(cfg.listen_path, sizeof cfg.listen_path, listen_name) ||
        resolve_path(cfg.upstream_path, sizeof cfg.upstream_path, upstream_name) ||
        (ctl_name && resolve_path(cfg.ctl_path, sizeof cfg.ctl_path, ctl_name))) {
        fprintf(stderr, "elve-wl-relay: cannot resolve socket paths (XDG_RUNTIME_DIR unset?)\n"); return 2;
    }
    if (!strcmp(cfg.listen_path, cfg.upstream_path)) { fprintf(stderr, "elve-wl-relay: listen and upstream are the same socket\n"); return 2; }

    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa = { .sa_handler = on_signal }; sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL); sigaction(SIGHUP, &sa, NULL);

    // The compositor must be reachable before anything is announced.
    int probe = connect_upstream();
    if (probe < 0) { fprintf(stderr, "elve-wl-relay: cannot connect to the compositor at %s: %s\n", cfg.upstream_path, strerror(errno)); return 3; }
    close(probe);

    g_listen = make_listener(cfg.listen_path);
    if (g_listen < 0) { fprintf(stderr, "elve-wl-relay: cannot listen on %s: %s\n", cfg.listen_path, strerror(errno)); return 3; }
    if (cfg.ctl_path[0]) {
        g_ctl_listen = make_listener(cfg.ctl_path);
        if (g_ctl_listen < 0) { fprintf(stderr, "elve-wl-relay: cannot listen on %s: %s\n", cfg.ctl_path, strerror(errno)); return 3; }
    }
    for (int i = 0; i < MAX_CTL; i++) g_ctl[i] = -1;
    LOG("relaying %s -> %s (target title \"%s\", opaque-region fix %s%s)", cfg.listen_path, cfg.upstream_path, cfg.title,
        cfg.fix_opaque ? "on" : "off", cfg.force_argb ? ", force ARGB" : "");
    printf("ready\n"); fflush(stdout);                                       // the launcher waits for this line

    time_t started = time(NULL), idle_since = 0;
    while (!g_quit) {
        struct pollfd p[1 + 1 + MAX_CTL + MAX_SESS * 4]; int nfd = 0;
        int kind[sizeof p / sizeof p[0]], idx[sizeof p / sizeof p[0]], sub[sizeof p / sizeof p[0]];
#define ADD(fd_, ev_, k_, i_, s_) do { p[nfd].fd = (fd_); p[nfd].events = (ev_); p[nfd].revents = 0; kind[nfd] = (k_); idx[nfd] = (i_); sub[nfd] = (s_); nfd++; } while (0)
        ADD(g_listen, POLLIN, 0, 0, 0);
        if (g_ctl_listen >= 0) ADD(g_ctl_listen, POLLIN, 1, 0, 0);
        for (int i = 0; i < MAX_CTL; i++) if (g_ctl[i] >= 0) ADD(g_ctl[i], POLLIN, 2, i, 0);
        int live = 0;
        for (int i = 0; i < MAX_SESS; i++) {
            struct sess *s = &g_sess[i]; if (!s->used) continue;
            live++;
            struct dir *dd[2] = { &s->c2s, &s->s2c };
            for (int j = 0; j < 2; j++) {
                short rd = dd[j]->out.len < OUT_LIMIT ? POLLIN : 0;
                ADD(dd[j]->from, rd, 3, i, j);
                if (dd[j]->out.len) ADD(dd[j]->to, POLLOUT, 4, i, j);
            }
        }
        if (poll(p, nfd, 1000) < 0 && errno != EINTR) break;
        for (int k = 0; k < nfd; k++) {
            if (!p[k].revents) continue;
            if (kind[k] == 0) { if (p[k].revents & POLLIN) accept_client(); }
            else if (kind[k] == 1) {
                if (p[k].revents & POLLIN) {
                    int c = accept4(g_ctl_listen, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC), slot = -1;
                    for (int i = 0; c >= 0 && i < MAX_CTL; i++) if (g_ctl[i] < 0) { slot = i; break; }
                    if (c >= 0 && slot < 0) close(c); else if (c >= 0) { g_ctl[slot] = c; g_ctl_len[slot] = 0; }
                }
            } else if (kind[k] == 2) {
                if (g_ctl[idx[k]] >= 0 && (p[k].revents & (POLLIN | POLLHUP | POLLERR))) ctl_read(idx[k]);
            } else if (kind[k] == 3) {
                struct sess *s = &g_sess[idx[k]]; if (!s->used) continue;
                struct dir *d = sub[k] == 0 ? &s->c2s : &s->s2c;
                if (p[k].revents & (POLLIN | POLLHUP | POLLERR)) {
                    int r = read_dir(d);
                    if (r < 0) {
                        // Deliver what arrived before the hang-up, then drop the session.
                        if (sub[k] == 0) process_c2s(s); else process_s2c(s);
                        flush_dir(&s->c2s); flush_dir(&s->s2c);
                        LOG("%s closed the connection", sub[k] == 0 ? "client" : "compositor");
                        sess_free(s);
                        continue;
                    }
                    if (sub[k] == 0) {
                        process_c2s(s);
                        flush_dir(&s->c2s);
                    } else {
                        int had = s->reserved;
                        process_s2c(s);
                        flush_dir(&s->s2c);
                        if (!had && s->reserved && g_region.mode != 2) apply_all(s);
                        // Blur was requested before the relay had the ids / registry names it needs: retry now.
                        else if (g_blur && s->blur_pending && s->reserved && s->spare[0] && s->spare[1]
                                 && (s->glob_ext || s->glob_kde) && g_region.mode != 2) apply_all(s);
                    }
                }
            } else if (kind[k] == 4) {
                struct sess *s = &g_sess[idx[k]]; if (!s->used) continue;
                flush_dir(sub[k] == 0 ? &s->c2s : &s->s2c);
            }
        }
        for (int i = 0; i < MAX_SESS; i++) {
            struct sess *s = &g_sess[i];
            if (s->used && (s->c2s.eof || s->s2c.eof)) { LOG("write failed, dropping connection"); sess_free(s); }
        }
        // Lifetime: leave once the shell is gone (or never came).
        live = 0; for (int i = 0; i < MAX_SESS; i++) live += g_sess[i].used;
        if (live) idle_since = 0;
        else if (!idle_since) idle_since = time(NULL);
        if (cfg.exit_when_idle) {
            if (g_ever_sessions && !live && time(NULL) - idle_since >= 3) { LOG("no clients left, exiting"); break; }
            if (!g_ever_sessions && time(NULL) - started >= 120) { LOG("no client connected, exiting"); break; }
        }
    }
    for (int i = 0; i < MAX_SESS; i++) sess_free(&g_sess[i]);
    unlink(cfg.listen_path);
    if (cfg.ctl_path[0]) unlink(cfg.ctl_path);
    return 0;
}
