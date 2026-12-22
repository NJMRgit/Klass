#define _GNU_SOURCE

#include <sys/mman.h>
#include <sys/select.h>
// slow-csd (tools/test-mode.sh): a Wayland window like Electron's at its start: client-side shadow margin, and slow to commit a size it is asked for (-d ms per configure)
// build: wayland-scanner client-header/private-code xdg-shell.xml, then cc -I. slow-csd.c xdg-shell-protocol.c -lwayland-client
// csd: a client-side-decorated Wayland window like Chromium/Electron's: buffer larger than window geometry (transparent shadow margin S)

#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <time.h>
static struct wl_compositor *comp; static struct wl_shm *shm; static struct xdg_wm_base *wm;
static struct wl_surface *surf; static struct xdg_surface *xs; static struct xdg_toplevel *top;
static int S = 40, defw = 800, defh = 600, curw, curh, mapped;
static unsigned color = 0xff3355aa;
static void draw(int w, int h) {
    int bw = w + 2 * S, bh = h + 2 * S, stride = bw * 4, size = stride * bh;
    int fd = memfd_create("b", 0); ftruncate(fd, size);
    unsigned *p = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (int y = 0; y < bh; y++) for (int x = 0; x < bw; x++) {
        int in = x >= S && x < S + w && y >= S && y < S + h;
        p[y * bw + x] = in ? color : 0x40000000;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, bw, bh, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool); close(fd);
    xdg_surface_set_window_geometry(xs, S, S, w, h);
    wl_surface_attach(surf, b, 0, 0);
    wl_surface_damage_buffer(surf, 0, 0, bw, bh);
    wl_surface_commit(surf);
    curw = w; curh = h;
}
static int pw, ph;
static void tl_conf(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) { pw = w; ph = h; }
static void tl_close(void *d, struct xdg_toplevel *t) { exit(0); }
static const struct xdg_toplevel_listener tll = { tl_conf, tl_close };
static int delay_ms = 0;
static void xs_conf(void *d, struct xdg_surface *x, uint32_t serial) {
    if (mapped && delay_ms) { usleep(delay_ms * 1000); }
    xdg_surface_ack_configure(x, serial);
    int w = pw > 0 ? pw : (curw ? curw : defw), h = ph > 0 ? ph : (curh ? curh : defh);
    draw(w, h); mapped = 1;
}
static const struct xdg_surface_listener xsl = { xs_conf };
static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t s) { xdg_wm_base_pong(b, s); }
static const struct xdg_wm_base_listener wml = { wm_ping };
static void reg(void *d, struct wl_registry *r, uint32_t id, const char *i, uint32_t v) {
    if (!strcmp(i, "wl_compositor")) comp = wl_registry_bind(r, id, &wl_compositor_interface, 4);
    else if (!strcmp(i, "wl_shm")) shm = wl_registry_bind(r, id, &wl_shm_interface, 1);
    else if (!strcmp(i, "xdg_wm_base")) { wm = wl_registry_bind(r, id, &xdg_wm_base_interface, 1); xdg_wm_base_add_listener(wm, &wml, 0); }
}
static void regrm(void *d, struct wl_registry *r, uint32_t id) {}
static const struct wl_registry_listener rl = { reg, regrm };
int main(int argc, char **argv) {
    const char *title = "klass-csd"; int resize_after = 0, rw = 0, rh = 0, minw = 0, minh = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-s")) S = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-t")) title = argv[++i];
        else if (!strcmp(argv[i], "-g")) { defw = atoi(argv[++i]); defh = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "-r")) { resize_after = atoi(argv[++i]); rw = atoi(argv[++i]); rh = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "-m")) { minw = atoi(argv[++i]); minh = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "-d")) delay_ms = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-c")) color = strtoul(argv[++i], 0, 16);
    }
    struct wl_display *dpy = wl_display_connect(0);
    struct wl_registry *r = wl_display_get_registry(dpy); wl_registry_add_listener(r, &rl, 0);
    wl_display_roundtrip(dpy);
    surf = wl_compositor_create_surface(comp);
    xs = xdg_wm_base_get_xdg_surface(wm, surf); xdg_surface_add_listener(xs, &xsl, 0);
    top = xdg_surface_get_toplevel(xs); xdg_toplevel_add_listener(top, &tll, 0);
    xdg_toplevel_set_title(top, title); xdg_toplevel_set_app_id(top, "klass-csd");
    if (minw) xdg_toplevel_set_min_size(top, minw, minh);
    wl_surface_commit(surf);
    time_t t0 = time(0); int done = 0;
    while (wl_display_dispatch_pending(dpy) >= 0) {
        if (resize_after && mapped && !done && time(0) - t0 >= resize_after) { done = 1; draw(rw, rh); }
        wl_display_flush(dpy);
        if (wl_display_prepare_read(dpy) == 0) {
            fd_set f; FD_ZERO(&f); FD_SET(wl_display_get_fd(dpy), &f); struct timeval tv = {0, 100000};
            if (select(wl_display_get_fd(dpy) + 1, &f, 0, 0, &tv) > 0) wl_display_read_events(dpy); else wl_display_cancel_read(dpy);
        }
    }
    return 0;
}
