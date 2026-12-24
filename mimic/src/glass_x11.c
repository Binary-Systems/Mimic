/* glass_x11.c — X11 EXORterm glass with GIGI-style cut and paste. */

#include "brand.h"
#include "glass.h"
#include "vdg.h"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

static Display *dpy;
static Window win;
static GC gc;
static XFontStruct *font;
static XFontStruct *draw_font;
static int draw_font_px;
static Atom wm_delete, clipboard, utf8, targets, primary_atom;
static int cell_w = 8, cell_h = 16, pad = 6;
static unsigned long paper, ink, sel;
static char *clip_text;
static int click_count;
static Time click_time;
static int click_x, click_y;
static int win_w, win_h;
static int fullscreen;
static Atom net_wm_state, net_wm_fullscreen;

static void glass_native_size(int *w, int *h)
{
    if (glass_is_vdg()) {
        *w = glass_vdg_width() * 2 + pad * 2;
        *h = glass_vdg_height() * 2 + pad * 2;
    } else {
        *w = glass_cols() * cell_w + pad * 2;
        *h = glass_rows() * cell_h + pad * 2;
    }
}

static void glass_layout(double *scale, int *ox, int *oy)
{
    int nw, nh;
    double sx, sy;
    glass_native_size(&nw, &nh);
    sx = nw > 0 ? (double)win_w / nw : 1.0;
    sy = nh > 0 ? (double)win_h / nh : 1.0;
    *scale = sx < sy ? sx : sy;
    if (*scale < 0.25) *scale = 0.25;
    *ox = (int)((win_w - nw * *scale) / 2.0);
    *oy = (int)((win_h - nh * *scale) / 2.0);
}

static unsigned long pack_rgb(uint32_t rgb)
{
    Visual *v = DefaultVisual(dpy, DefaultScreen(dpy));
    unsigned long r = (rgb >> 16) & 0xff;
    unsigned long g = (rgb >> 8) & 0xff;
    unsigned long b = rgb & 0xff;
    unsigned long rm = v->red_mask, gm = v->green_mask, bm = v->blue_mask;
    int rs = 0, gs = 0, bs = 0;
    unsigned long rmax = 0, gmax = 0, bmax = 0;
    while (rm && (rm & 1) == 0) { rm >>= 1; rs++; }
    while (gm && (gm & 1) == 0) { gm >>= 1; gs++; }
    while (bm && (bm & 1) == 0) { bm >>= 1; bs++; }
    rmax = rm;
    gmax = gm;
    bmax = bm;
    if (rmax) r = r * rmax / 255;
    if (gmax) g = g * gmax / 255;
    if (bmax) b = b * bmax / 255;
    return (r << rs) | (g << gs) | (b << bs);
}

static void set_fullscreen(int on)
{
    XEvent e;
    if (!dpy || !win) return;
    memset(&e, 0, sizeof e);
    e.xclient.type = ClientMessage;
    e.xclient.window = win;
    e.xclient.message_type = net_wm_state;
    e.xclient.format = 32;
    e.xclient.data.l[0] = on ? 1 : 0;
    e.xclient.data.l[1] = (long)net_wm_fullscreen;
    e.xclient.data.l[3] = 1;
    XSendEvent(dpy, DefaultRootWindow(dpy), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &e);
    fullscreen = on;
    XFlush(dpy);
}

static void sync_fullscreen(void)
{
    Atom type;
    int fmt;
    unsigned long nitems, after, i;
    unsigned char *data = NULL;
    fullscreen = 0;
    if (!dpy || !win) return;
    if (XGetWindowProperty(dpy, win, net_wm_state, 0, 64, False, XA_ATOM,
                           &type, &fmt, &nitems, &after, &data) != Success || !data)
        return;
    if (type == XA_ATOM && fmt == 32) {
        Atom *atoms = (Atom *)data;
        for (i = 0; i < nitems; i++) {
            if (atoms[i] == net_wm_fullscreen) fullscreen = 1;
        }
    }
    XFree(data);
}

static void set_min_size(void)
{
    XSizeHints hints;
    int nw, nh;
    if (!dpy || !win) return;
    glass_native_size(&nw, &nh);
    memset(&hints, 0, sizeof hints);
    hints.flags = PMinSize;
    hints.min_width = nw;
    hints.min_height = nh;
    XSetWMNormalHints(dpy, win, &hints);
}

static int image_bpp(void)
{
    XPixmapFormatValues *fmts;
    int n = 0, i, bpp = 32;
    int depth = DefaultDepth(dpy, DefaultScreen(dpy));
    fmts = XListPixmapFormats(dpy, &n);
    if (fmts) {
        for (i = 0; i < n; i++) {
            if (fmts[i].depth == depth) {
                bpp = fmts[i].bits_per_pixel;
                break;
            }
        }
        XFree(fmts);
    }
    if (bpp < 8) bpp = 32;
    return bpp;
}

static XFontStruct *font_for_scale(double scale)
{
    int px, try_px;
    char spec[96];
    XFontStruct *loaded;
    if (!font) return NULL;
    px = (int)((font->ascent + font->descent) * scale + 0.5);
    if (px < 8) px = 8;
    if (draw_font && draw_font_px == px) return draw_font;
    loaded = NULL;
    for (try_px = px; try_px >= px - 2 && try_px >= 8 && !loaded; try_px--) {
        snprintf(spec, sizeof spec,
                 "-misc-fixed-medium-r-normal--%d-*-*-*-*-*-iso8859-1", try_px);
        loaded = XLoadQueryFont(dpy, spec);
        if (!loaded) {
            snprintf(spec, sizeof spec, "-*-fixed-medium-r-*-*-%d-*-*-*-*-*-*-*", try_px);
            loaded = XLoadQueryFont(dpy, spec);
        }
    }
    if (!loaded) return font;
    if (draw_font && draw_font != font) XFreeFont(dpy, draw_font);
    draw_font = loaded;
    draw_font_px = px;
    return draw_font;
}

static int cell_at(int x, int y, int clamp, int *col, int *row)
{
    int c, r;
    int cw = cell_w, ch = cell_h, ox = 0, oy = 0;
    double scale;
    int box_x, box_y;
    glass_layout(&scale, &box_x, &box_y);
    x = (int)((x - box_x) / scale) - pad;
    y = (int)((y - box_y) / scale) - pad;
    if (glass_is_vdg()) {
        cw = glass_vdg_cell_w() * 2;
        ch = glass_vdg_cell_h() * 2;
        ox = 32;
        oy = 24;
    }
    if (!clamp && (x < ox || y < oy || x >= ox + glass_cols() * cw || y >= oy + glass_rows() * ch))
        return 0;
    c = (x - ox) / cw;
    r = (y - oy) / ch;
    if (c < 0) c = 0;
    if (r < 0) r = 0;
    if (c >= glass_cols()) c = glass_cols() - 1;
    if (r >= glass_rows()) r = glass_rows() - 1;
    *col = c;
    *row = r;
    return 1;
}

static void own_clip(Time time)
{
    XSetSelectionOwner(dpy, primary_atom, win, time);
    XSetSelectionOwner(dpy, clipboard, win, time);
}

static void draw(void)
{
    uint8_t cells[GLASS_ROWS][GLASS_COLS];
    uint8_t invert[GLASS_ROWS][GLASS_COLS];
    int cx, cy, inv_video, c0, r0, c1, r1, have_sel;
    int r, c;
    if (!dpy) return;
    glass_frame(cells, invert, &cx, &cy, &inv_video);
    have_sel = glass_sel_span(&c0, &r0, &c1, &r1);
    XSetForeground(dpy, gc, paper);
    XFillRectangle(dpy, win, gc, 0, 0, (unsigned)win_w, (unsigned)win_h);
    if (glass_is_vdg()) {
        static uint32_t rgb[GLASS_VDG_MAX_H * GLASS_VDG_MAX_W];
        double scale;
        int box_x, box_y, dw, dh, x, y;
        int vw = glass_vdg_width();
        int vh = glass_vdg_height();
        int depth = DefaultDepth(dpy, DefaultScreen(dpy));
        Visual *visual = DefaultVisual(dpy, DefaultScreen(dpy));
        XImage *img;
        char *data;
        int bpp, bytes;
        glass_layout(&scale, &box_x, &box_y);
        dw = (int)(vw * 2 * scale + 0.5);
        dh = (int)(vh * 2 * scale + 0.5);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        glass_vdg_frame(rgb, vw);
        bpp = image_bpp();
        bytes = (bpp + 7) / 8;
        data = calloc((size_t)dw * (size_t)dh, (size_t)bytes);
        if (data) {
            int padbits = bpp <= 8 ? 8 : (bpp <= 16 ? 16 : 32);
            img = XCreateImage(dpy, visual, (unsigned)depth, ZPixmap, 0, data,
                               (unsigned)dw, (unsigned)dh, padbits, 0);
            if (img) img->bits_per_pixel = bpp;
            if (img) {
                for (y = 0; y < dh; y++) {
                    int sy = y * vh / dh;
                    for (x = 0; x < dw; x++) {
                        int sx = x * vw / dw;
                        XPutPixel(img, x, y, pack_rgb(rgb[sy * vw + sx]));
                    }
                }
                XPutImage(dpy, win, gc, img, 0, 0,
                          box_x + (int)(pad * scale), box_y + (int)(pad * scale),
                          (unsigned)dw, (unsigned)dh);
                img->data = NULL;
                XDestroyImage(img);
            }
            free(data);
        }
        if (have_sel) {
            XSetForeground(dpy, gc, ink);
            XSetFunction(dpy, gc, GXxor);
            for (r = 0; r < glass_rows(); r++) {
                for (c = 0; c < glass_cols(); c++) {
                    int selected = 0;
                    int x0, y0, cw, ch;
                    if (r > r0 && r < r1) selected = 1;
                    else if (r0 == r1 && r == r0 && c >= c0 && c <= c1) selected = 1;
                    else if (r == r0 && r != r1 && c >= c0) selected = 1;
                    else if (r == r1 && r != r0 && c <= c1) selected = 1;
                    if (!selected) continue;
                    x0 = box_x + (int)((pad + 32 + c * glass_vdg_cell_w() * 2) * scale);
                    y0 = box_y + (int)((pad + 24 + r * glass_vdg_cell_h() * 2) * scale);
                    cw = (int)(glass_vdg_cell_w() * 2 * scale + 0.5);
                    ch = (int)(glass_vdg_cell_h() * 2 * scale + 0.5);
                    if (cw < 1) cw = 1;
                    if (ch < 1) ch = 1;
                    XFillRectangle(dpy, win, gc, x0, y0, (unsigned)cw, (unsigned)ch);
                }
            }
            XSetFunction(dpy, gc, GXcopy);
        }
        XFlush(dpy);
        return;
    }
    {
        double scale;
        int box_x, box_y;
        XFontStruct *face;
        glass_layout(&scale, &box_x, &box_y);
        face = font_for_scale(scale);
        if (face) XSetFont(dpy, gc, face->fid);
        for (r = 0; r < glass_rows(); r++) {
            for (c = 0; c < glass_cols(); c++) {
                int x = box_x + (int)((pad + c * cell_w) * scale);
                int y = box_y + (int)((pad + r * cell_h) * scale);
                int cw = (int)(cell_w * scale + 0.5);
                int ch = (int)(cell_h * scale + 0.5);
                int selected = 0;
                int reverse;
                int tx, ty;
                char chs = (char)(cells[r][c] ? cells[r][c] : ' ');
                if (cw < 1) cw = 1;
                if (ch < 1) ch = 1;
                if (have_sel) {
                    if (r > r0 && r < r1) selected = 1;
                    else if (r0 == r1 && r == r0 && c >= c0 && c <= c1) selected = 1;
                    else if (r == r0 && r != r1 && c >= c0) selected = 1;
                    else if (r == r1 && r != r0 && c <= c1) selected = 1;
                }
                reverse = invert[r][c] || inv_video || (c == cx && r == cy);
                if (selected) reverse = !reverse;
                XSetForeground(dpy, gc, reverse ? ink : paper);
                XFillRectangle(dpy, win, gc, x, y, (unsigned)cw, (unsigned)ch);
                XSetForeground(dpy, gc, reverse ? paper : ink);
                if (face) {
                    tx = x + (cw - face->max_bounds.width) / 2;
                    ty = y + (ch - (face->ascent + face->descent)) / 2 + face->ascent;
                    if (tx < x) tx = x;
                    XDrawString(dpy, win, gc, tx, ty, &chs, 1);
                }
            }
        }
    }
    XFlush(dpy);
}

static void request_paste(Atom which)
{
    XConvertSelection(dpy, which, utf8, clipboard, win, CurrentTime);
}

int glass_plat_available(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d) return 0;
    XCloseDisplay(d);
    return 1;
}

int glass_plat_open(const char *title)
{
    XSetWindowAttributes attr;
    XColor exact, closest;
    Colormap cmap;
    if (win) return 0;
    dpy = XOpenDisplay(NULL);
    if (!dpy) return -1;
    if (glass_is_vdg()) {
        win_w = glass_vdg_width() * 2 + pad * 2;
        win_h = glass_vdg_height() * 2 + pad * 2;
    } else {
        win_w = glass_cols() * cell_w + pad * 2;
        win_h = glass_rows() * cell_h + pad * 2;
    }
    win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 40, 40,
                              (unsigned)win_w, (unsigned)win_h, 1,
                              BlackPixel(dpy, DefaultScreen(dpy)),
                              BlackPixel(dpy, DefaultScreen(dpy)));
    XStoreName(dpy, win, title ? title : "EXORterm");
    {
        brand_id id = brand_from_title(title);
        XClassHint hint;
        char rgba_path[1024];
        hint.res_name = (char *)brand_wm_name(id);
        hint.res_class = (char *)brand_wm_class(id);
        XSetClassHint(dpy, win, &hint);
        if (brand_icon_rgba_path(id, rgba_path, sizeof rgba_path) == 0) {
            FILE *fp = fopen(rgba_path, "rb");
            if (fp) {
                unsigned char raw[64 * 64 * 4];
                if (fread(raw, 1, sizeof raw, fp) == sizeof raw) {
                    unsigned long *icon = calloc(2 + 64 * 64, sizeof(unsigned long));
                    Atom net_icon = XInternAtom(dpy, "_NET_WM_ICON", False);
                    int i;
                    if (icon) {
                        icon[0] = 64;
                        icon[1] = 64;
                        for (i = 0; i < 64 * 64; i++) {
                            unsigned a = raw[i * 4];
                            unsigned r = raw[i * 4 + 1];
                            unsigned g = raw[i * 4 + 2];
                            unsigned b = raw[i * 4 + 3];
                            icon[2 + i] = (a << 24) | (r << 16) | (g << 8) | b;
                        }
                        XChangeProperty(dpy, win, net_icon, XA_CARDINAL, 32,
                                        PropModeReplace, (unsigned char *)icon,
                                        2 + 64 * 64);
                        free(icon);
                    }
                }
                fclose(fp);
            }
        }
    }
    attr.event_mask = ExposureMask | KeyPressMask | ButtonPressMask |
                      ButtonReleaseMask | Button1MotionMask | StructureNotifyMask |
                      PropertyChangeMask;
    XChangeWindowAttributes(dpy, win, CWEventMask, &attr);
    wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    targets = XInternAtom(dpy, "TARGETS", False);
    primary_atom = XA_PRIMARY;
    net_wm_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    net_wm_fullscreen = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    fullscreen = 0;
    XSetWMProtocols(dpy, win, &wm_delete, 1);
    set_min_size();
    gc = XCreateGC(dpy, win, 0, NULL);
    font = XLoadQueryFont(dpy, "fixed");
    draw_font = font;
    draw_font_px = 0;
    if (font) {
        XSetFont(dpy, gc, font->fid);
        cell_w = font->max_bounds.width > 0 ? font->max_bounds.width : 8;
        cell_h = font->ascent + font->descent + 2;
        if (!glass_is_vdg()) {
            win_w = glass_cols() * cell_w + pad * 2;
            win_h = glass_rows() * cell_h + pad * 2;
            XResizeWindow(dpy, win, (unsigned)win_w, (unsigned)win_h);
        }
        set_min_size();
    }
    cmap = DefaultColormap(dpy, DefaultScreen(dpy));
    paper = BlackPixel(dpy, DefaultScreen(dpy));
    ink = WhitePixel(dpy, DefaultScreen(dpy));
    sel = ink;
    if (XAllocNamedColor(dpy, cmap, "#06300c", &exact, &closest)) paper = closest.pixel;
    if (XAllocNamedColor(dpy, cmap, "#59f273", &exact, &closest)) ink = closest.pixel;
    (void)sel;
    XSetWindowBackground(dpy, win, paper);
    XMapRaised(dpy, win);
    XFlush(dpy);
    return 0;
}

void glass_plat_close(void)
{
    if (!dpy) return;
    if (draw_font && draw_font != font) XFreeFont(dpy, draw_font);
    if (font) XFreeFont(dpy, font);
    if (gc) XFreeGC(dpy, gc);
    if (win) XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    dpy = NULL;
    win = 0;
    gc = 0;
    font = NULL;
    draw_font = NULL;
    draw_font_px = 0;
    fullscreen = 0;
    free(clip_text);
    clip_text = NULL;
}

void glass_plat_pump(void)
{
    if (!dpy) return;
    while (XPending(dpy)) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == Expose) draw();
        else if (ev.type == ConfigureNotify) {
            win_w = ev.xconfigure.width;
            win_h = ev.xconfigure.height;
            draw();
        } else if (ev.type == PropertyNotify && ev.xproperty.atom == net_wm_state) {
            sync_fullscreen();
        } else if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == wm_delete)
            glass_request_close();
        else if (ev.type == ButtonPress && ev.xbutton.button == 1) {
            int col = 0, row = 0;
            int clicks = 1;
            if (!cell_at(ev.xbutton.x, ev.xbutton.y, 0, &col, &row)) continue;
            if (click_time && ev.xbutton.time - click_time < 400 &&
                abs(ev.xbutton.x - click_x) < 4 && abs(ev.xbutton.y - click_y) < 4)
                clicks = click_count + 1;
            click_count = clicks;
            click_time = ev.xbutton.time;
            click_x = ev.xbutton.x;
            click_y = ev.xbutton.y;
            glass_sel_begin(col, row, clicks, (ev.xbutton.state & ShiftMask) != 0);
            draw();
        } else if (ev.type == MotionNotify) {
            int col = 0, row = 0;
            if (!cell_at(ev.xmotion.x, ev.xmotion.y, 1, &col, &row)) continue;
            glass_sel_drag(col, row);
            draw();
        } else if (ev.type == ButtonRelease && ev.xbutton.button == 1) {
            glass_sel_end();
            if (glass_sel_live()) own_clip(ev.xbutton.time);
            draw();
        } else if (ev.type == ButtonPress && ev.xbutton.button == 2) {
            request_paste(primary_atom);
        } else if (ev.type == ButtonPress && ev.xbutton.button == 3) {
            request_paste(clipboard);
        } else if (ev.type == KeyPress) {
            char buf[32];
            KeySym sym = 0;
            int n = XLookupString(&ev.xkey, buf, (int)sizeof buf, &sym, NULL);
            if ((ev.xkey.state & ControlMask) && (ev.xkey.state & ShiftMask) &&
                (sym == XK_v || sym == XK_V)) {
                request_paste(clipboard);
                continue;
            }
            if ((ev.xkey.state & ControlMask) && (ev.xkey.state & ShiftMask) &&
                (sym == XK_c || sym == XK_C)) {
                glass_copy(1);
                own_clip(ev.xkey.time);
                continue;
            }
            if ((ev.xkey.state & ControlMask) && !(ev.xkey.state & ShiftMask) &&
                (sym == XK_c || sym == XK_C || (n == 1 && (unsigned char)buf[0] == 0x03))) {
                glass_push_key(0x03);
                continue;
            }
            if (sym == XK_Break) {
                glass_push_key(0x03);
                continue;
            }
            if (sym == XK_F11) {
                set_fullscreen(!fullscreen);
                continue;
            }
            if ((ev.xkey.state & ControlMask) && (sym == XK_v || sym == XK_V)) {
                request_paste(clipboard);
                continue;
            }
            if (sym == XK_Return || sym == XK_KP_Enter) glass_push_key('\r');
            else if (sym == XK_Caps_Lock)
                glass_push_key(0); /* CoCo SHIFT-0 lowercase toggle */
            else if (sym == XK_BackSpace || sym == XK_Delete || sym == XK_KP_Delete)
                glass_push_key(0x08);
            else if (n > 0) {
                int i;
                for (i = 0; i < n; i++) {
                    unsigned char ch = (unsigned char)buf[i];
                    if (ch == 0x7F) ch = 0x08;
                    if (ch == 0x03) {
                        glass_push_key(0x03);
                        continue;
                    }
                    glass_push_key(ch);
                }
            }
        } else if (ev.type == SelectionRequest) {
            XSelectionRequestEvent *req = &ev.xselectionrequest;
            XSelectionEvent reply;
            memset(&reply, 0, sizeof reply);
            reply.type = SelectionNotify;
            reply.display = req->display;
            reply.requestor = req->requestor;
            reply.selection = req->selection;
            reply.target = req->target;
            reply.property = None;
            reply.time = req->time;
            if (clip_text && (req->target == utf8 || req->target == XA_STRING)) {
                XChangeProperty(dpy, req->requestor, req->property, req->target, 8,
                                PropModeReplace, (unsigned char *)clip_text,
                                (int)strlen(clip_text));
                reply.property = req->property;
            } else if (req->target == targets) {
                Atom list[3];
                list[0] = targets;
                list[1] = utf8;
                list[2] = XA_STRING;
                XChangeProperty(dpy, req->requestor, req->property, XA_ATOM, 32,
                                PropModeReplace, (unsigned char *)list, 3);
                reply.property = req->property;
            }
            XSendEvent(dpy, req->requestor, False, 0, (XEvent *)&reply);
        } else if (ev.type == SelectionNotify) {
            Atom prop = ev.xselection.property;
            if (prop != None) {
                Atom type;
                int fmt;
                unsigned long nitems, after;
                unsigned char *data = NULL;
                if (XGetWindowProperty(dpy, win, prop, 0, 65536, True, AnyPropertyType,
                                       &type, &fmt, &nitems, &after, &data) == Success && data) {
                    glass_paste_text((char *)data);
                    XFree(data);
                }
            }
        }
    }
}

void glass_plat_redraw(void)
{
    draw();
}

void glass_plat_clipboard_set(const char *text)
{
    free(clip_text);
    clip_text = text ? strdup(text) : NULL;
    if (dpy && win) own_clip(CurrentTime);
}

char *glass_plat_clipboard_get(void)
{
    /* Paste from the keyboard or mouse requests the X selection and
     * types it when SelectionNotify arrives. A synchronous get is used
     * only when this process already owns the copied text. */
    return clip_text ? strdup(clip_text) : NULL;
}
