/* glass_mac.m — Cocoa EXORterm glass with GIGI-style cut and paste. */

#import <AppKit/AppKit.h>

#include "brand.h"
#include "glass.h"
#include "vdg.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const CGFloat kCellW = 9;
static const CGFloat kCellH = 16;
static const CGFloat kPad = 8;

@interface ExorGlassView : NSView
- (void)refresh;
@end

@interface ExorGlassDelegate : NSObject <NSWindowDelegate, NSApplicationDelegate>
@end

static NSWindow *glass_win;
static ExorGlassView *glass_view;
static ExorGlassDelegate *glass_del;
static int click_count;
static NSTimeInterval click_time;
static NSPoint click_point;
static NSBitmapImageRep *vdg_rep;
static int glass_dirty;

@interface TitleDragView : NSView
@end

@implementation TitleDragView
- (BOOL)mouseDownCanMoveWindow { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
    (void)event;
    return YES;
}
- (void)mouseDown:(NSEvent *)event
{
    [self.window performWindowDragWithEvent:event];
}
@end

@interface TitleLogoView : NSImageView
@end

@implementation TitleLogoView
- (BOOL)allowsVibrancy { return NO; }
- (BOOL)mouseDownCanMoveWindow { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
    (void)event;
    return YES;
}
- (void)mouseDown:(NSEvent *)event
{
    [self.window performWindowDragWithEvent:event];
}
@end

@interface TitleDragLabel : NSTextField
@end

@implementation TitleDragLabel
- (BOOL)mouseDownCanMoveWindow { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent *)event
{
    (void)event;
    return YES;
}
- (void)mouseDown:(NSEvent *)event
{
    [self.window performWindowDragWithEvent:event];
}
@end

static void install_brand_icon(brand_id id)
{
    char path[1024];
    NSImage *icon;
    NSImageView *tile;

    if (brand_icon_path(id, path, sizeof path) != 0) return;
    icon = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:path]];
    if (!icon) return;
    [NSApp setApplicationIconImage:icon];
    tile = [NSImageView imageViewWithImage:icon];
    tile.imageScaling = NSImageScaleProportionallyUpOrDown;
    NSApp.dockTile.contentView = tile;
    [NSApp.dockTile display];
}

static void install_brand(NSWindow *win, const char *title)
{
    brand_id id = brand_from_title(title);
    char path[1024];
    NSImage *logo = nil;
    TitleLogoView *mark;
    TitleDragLabel *label;
    TitleDragView *box;
    NSTitlebarAccessoryViewController *accessory;
    /* The APF mark is stacked. The EXORciser and CoCo nameplates are wide
     * and need a little more title-bar height than the Dragon mark. */
    int coco = (id == BRAND_COCO || id == BRAND_COCO1 || id == BRAND_COCO2 || id == BRAND_COCO3);
    CGFloat logoHeight = (id == BRAND_APF) ? 26 : (id == BRAND_EXOR || coco) ? 24 : 18;
    CGFloat boxHeight = (id == BRAND_APF || id == BRAND_EXOR || coco) ? 30 : 28;
    CGFloat logoWidth;
    CGFloat aspect;

    install_brand_icon(id);
    if (brand_logo_path(id, path, sizeof path) != 0) return;
    logo = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:path]];
    if (!logo) return;
    aspect = logo.size.height > 0 ? logo.size.width / logo.size.height : 1;
    logoWidth = ceil(logoHeight * aspect);
    logo.size = NSMakeSize(logoWidth, logoHeight);
    logo.template = NO;

    mark = [[TitleLogoView alloc] initWithFrame:NSMakeRect(0, (boxHeight - logoHeight) / 2.0, logoWidth, logoHeight)];
    mark.image = logo;
    mark.imageScaling = NSImageScaleProportionallyUpOrDown;
    mark.wantsLayer = YES;

    label = [TitleDragLabel labelWithString:[NSString stringWithUTF8String:title ? title : ""]];
    label.font = [NSFont titleBarFontOfSize:0];
    label.textColor = NSColor.labelColor;
    label.selectable = NO;
    label.editable = NO;
    label.frame = NSMakeRect(logoWidth + 8, (boxHeight - 18) / 2.0, 80, 18);

    box = [[TitleDragView alloc] initWithFrame:NSMakeRect(0, 0, logoWidth + 96, boxHeight)];
    [box addSubview:mark];
    [box addSubview:label];

    accessory = [[NSTitlebarAccessoryViewController alloc] init];
    accessory.layoutAttribute = NSLayoutAttributeLeft;
    accessory.view = box;
    win.titleVisibility = NSWindowTitleHidden;
    [win addTitlebarAccessoryViewController:accessory];
    if (title && title[0])
        [[NSProcessInfo processInfo] setProcessName:[NSString stringWithUTF8String:title]];
}

static void glass_native_size(CGFloat *w, CGFloat *h)
{
    if (glass_is_vdg()) {
        *w = glass_vdg_width() * 2 + kPad * 2;
        *h = glass_vdg_height() * 2 + kPad * 2;
    } else {
        *w = glass_cols() * kCellW + kPad * 2;
        *h = glass_rows() * kCellH + kPad * 2;
    }
}

static void glass_layout(NSRect bounds, CGFloat *scale, CGFloat *ox, CGFloat *oy)
{
    CGFloat nw, nh, sx, sy;
    glass_native_size(&nw, &nh);
    sx = nw > 0 ? bounds.size.width / nw : 1;
    sy = nh > 0 ? bounds.size.height / nh : 1;
    *scale = sx < sy ? sx : sy;
    if (*scale < 0.25) *scale = 0.25;
    *ox = (bounds.size.width - nw * *scale) / 2.0;
    *oy = (bounds.size.height - nh * *scale) / 2.0;
}

static int cell_at(NSView *view, NSPoint p, int clamp, int *col, int *row)
{
    NSRect b = view.bounds;
    CGFloat scale, box_x, box_y;
    CGFloat x, y;
    int c, r;
    CGFloat cw = kCellW, ch = kCellH;
    CGFloat ox = 0, oy = 0;
    glass_layout(b, &scale, &box_x, &box_y);
    x = (p.x - box_x) / scale - kPad;
    y = (b.size.height - p.y - box_y) / scale - kPad;
    if (glass_is_vdg()) {
        cw = glass_vdg_cell_w() * 2;
        ch = glass_vdg_cell_h() * 2;
        ox = 32;
        oy = 24;
    }
    if (!clamp && (x < ox || y < oy || x >= ox + glass_cols() * cw || y >= oy + glass_rows() * ch))
        return 0;
    c = (int)((x - ox) / cw);
    r = (int)((y - oy) / ch);
    if (c < 0) c = 0;
    if (r < 0) r = 0;
    if (c >= glass_cols()) c = glass_cols() - 1;
    if (r >= glass_rows()) r = glass_rows() - 1;
    *col = c;
    *row = r;
    return 1;
}

@implementation ExorGlassView

- (BOOL)isFlipped { return NO; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)becomeFirstResponder { return YES; }

- (void)refresh
{
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirty
{
    uint8_t cells[GLASS_ROWS][GLASS_COLS];
    uint8_t invert[GLASS_ROWS][GLASS_COLS];
    int cx, cy, inv_video, c0, r0, c1, r1, have_sel;
    int r, c;
    CGFloat scale, box_x, box_y, native_w, native_h;
    NSFont *font;
    NSColor *paper = [NSColor colorWithCalibratedRed:0.02 green:0.08 blue:0.03 alpha:1];
    NSColor *ink = [NSColor colorWithCalibratedRed:0.35 green:0.95 blue:0.45 alpha:1];
    (void)dirty;
    glass_layout(self.bounds, &scale, &box_x, &box_y);
    glass_native_size(&native_w, &native_h);
    font = [NSFont fontWithName:@"Menlo" size:13 * scale];
    if (!font) font = [NSFont userFixedPitchFontOfSize:13 * scale];
    glass_frame(cells, invert, &cx, &cy, &inv_video);
    have_sel = glass_sel_span(&c0, &r0, &c1, &r1);
    [paper setFill];
    NSRectFill(self.bounds);
    if (glass_is_vdg()) {
        static uint32_t rgb[GLASS_VDG_MAX_H * GLASS_VDG_MAX_W];
        int x, y;
        int vw = glass_vdg_width();
        int vh = glass_vdg_height();
        glass_vdg_frame(rgb, vw);
        if (!vdg_rep || [vdg_rep pixelsWide] != vw || [vdg_rep pixelsHigh] != vh) {
            vdg_rep = [[NSBitmapImageRep alloc]
                initWithBitmapDataPlanes:NULL
                              pixelsWide:vw
                              pixelsHigh:vh
                           bitsPerSample:8
                         samplesPerPixel:4
                                hasAlpha:YES
                                isPlanar:NO
                          colorSpaceName:NSCalibratedRGBColorSpace
                             bytesPerRow:vw * 4
                            bitsPerPixel:32];
        }
        for (y = 0; y < vh; y++) {
            unsigned char *row = [vdg_rep bitmapData] + y * vw * 4;
            for (x = 0; x < vw; x++) {
                uint32_t p = rgb[y * vw + x];
                row[x * 4 + 0] = (unsigned char)(p >> 16);
                row[x * 4 + 1] = (unsigned char)(p >> 8);
                row[x * 4 + 2] = (unsigned char)p;
                row[x * 4 + 3] = 255;
            }
        }
        [vdg_rep drawInRect:NSMakeRect(box_x + kPad * scale, box_y + kPad * scale,
                                       vw * 2 * scale, vh * 2 * scale)
                   fromRect:NSZeroRect
                  operation:NSCompositingOperationCopy
                   fraction:1.0
             respectFlipped:YES
                      hints:@{ NSImageHintInterpolation: @(NSImageInterpolationNone) }];
        if (have_sel) {
            [[NSColor colorWithCalibratedWhite:1 alpha:0.35] setFill];
            for (r = 0; r < glass_rows(); r++) {
                for (c = 0; c < glass_cols(); c++) {
                    int selected = 0;
                    CGFloat native_y;
                    if (r > r0 && r < r1) selected = 1;
                    else if (r0 == r1 && r == r0 && c >= c0 && c <= c1) selected = 1;
                    else if (r == r0 && r != r1 && c >= c0) selected = 1;
                    else if (r == r1 && r != r0 && c <= c1) selected = 1;
                    if (!selected) continue;
                    native_y = native_h - kPad - 24 - (r + 1) * glass_vdg_cell_h() * 2;
                    NSRectFillUsingOperation(
                        NSMakeRect(box_x + (kPad + 32 + c * glass_vdg_cell_w() * 2) * scale,
                                   box_y + native_y * scale,
                                   glass_vdg_cell_w() * 2 * scale,
                                   glass_vdg_cell_h() * 2 * scale),
                        NSCompositingOperationSourceOver);
                }
            }
        }
        return;
    }
    for (r = 0; r < glass_rows(); r++) {
        for (c = 0; c < glass_cols(); c++) {
            CGFloat native_y = native_h - kPad - (r + 1) * kCellH;
            NSRect cell = NSMakeRect(box_x + (kPad + c * kCellW) * scale,
                                     box_y + native_y * scale,
                                     kCellW * scale, kCellH * scale);
            int selected = 0;
            int reverse;
            unichar uch;
            NSString *s;
            NSDictionary *attrs;
            if (have_sel) {
                if (r > r0 && r < r1) selected = 1;
                else if (r0 == r1 && r == r0 && c >= c0 && c <= c1) selected = 1;
                else if (r == r0 && r != r1 && c >= c0) selected = 1;
                else if (r == r1 && r != r0 && c <= c1) selected = 1;
            }
            reverse = invert[r][c] || inv_video || (c == cx && r == cy);
            if (selected) reverse = !reverse;
            if (reverse) {
                [ink setFill];
                NSRectFill(cell);
            }
            uch = cells[r][c] ? cells[r][c] : ' ';
            s = [NSString stringWithCharacters:&uch length:1];
            attrs = @{
                NSFontAttributeName: font,
                NSForegroundColorAttributeName: reverse ? paper : ink
            };
            [s drawAtPoint:NSMakePoint(cell.origin.x + scale, cell.origin.y + scale) withAttributes:attrs];
        }
    }
}

- (void)mouseDown:(NSEvent *)event
{
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    int col = 0, row = 0;
    int clicks = 1;
    [self.window makeFirstResponder:self];
    if (!cell_at(self, p, 0, &col, &row)) return;
    if (click_time && event.timestamp - click_time < 0.4 &&
        fabs(p.x - click_point.x) < 4 && fabs(p.y - click_point.y) < 4)
        clicks = click_count + 1;
    click_count = clicks;
    click_time = event.timestamp;
    click_point = p;
    glass_sel_begin(col, row, clicks, (event.modifierFlags & NSEventModifierFlagShift) != 0);
    [self refresh];
}

- (void)mouseDragged:(NSEvent *)event
{
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    int col = 0, row = 0;
    if (!cell_at(self, p, 1, &col, &row)) return;
    glass_sel_drag(col, row);
    [self refresh];
}

- (void)mouseUp:(NSEvent *)event
{
    (void)event;
    glass_sel_end();
    [self refresh];
}

- (void)rightMouseDown:(NSEvent *)event
{
    NSMenu *menu = [[NSMenu alloc] init];
    NSMenuItem *cut = [[NSMenuItem alloc] initWithTitle:@"Cut" action:@selector(cutText:) keyEquivalent:@""];
    NSMenuItem *copy = [[NSMenuItem alloc] initWithTitle:@"Copy" action:@selector(copyText:) keyEquivalent:@""];
    NSMenuItem *paste = [[NSMenuItem alloc] initWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@""];
    cut.target = glass_del;
    copy.target = glass_del;
    paste.target = glass_del;
    [menu addItem:cut];
    [menu addItem:copy];
    [menu addItem:paste];
    [NSMenu popUpContextMenu:menu withEvent:event forView:self];
}

- (void)flagsChanged:(NSEvent *)event
{
    /* Caps Lock is CoCo SHIFT-0, the Color BASIC lowercase toggle. */
    if (event.keyCode == 57)
        glass_push_key(0);
}

- (void)keyDown:(NSEvent *)event
{
    NSString *chars = event.charactersIgnoringModifiers;
    NSEventModifierFlags mods = event.modifierFlags;
    if ((mods & NSEventModifierFlagCommand) && chars.length > 0) {
        unichar k = [chars characterAtIndex:0];
        if (k == 'c' || k == 'C') { glass_copy(1); return; }
        if (k == 'x' || k == 'X') { glass_cut(); return; }
        if (k == 'v' || k == 'V') { glass_paste_clipboard(); return; }
        if (k == 'q' || k == 'Q' || k == 'w' || k == 'W') {
            glass_request_close();
            return;
        }
    }
    if ((mods & NSEventModifierFlagControl) && !(mods & NSEventModifierFlagCommand) &&
        chars.length > 0) {
        unichar k = [chars characterAtIndex:0];
        if (k == 'c' || k == 'C' || k == 0x03) {
            glass_push_key(0x03);
            return;
        }
    }
    chars = event.characters;
    if (chars.length == 0) return;
    for (NSUInteger i = 0; i < chars.length; i++) {
        unichar k = [chars characterAtIndex:i];
        if (k == NSDeleteCharacter || k == NSBackspaceCharacter) glass_push_key(0x08);
        else if (k == 0x03) glass_push_key(0x03);
        else if (k == NSCarriageReturnCharacter || k == NSEnterCharacter) glass_push_key('\r');
        else if (k == 0x1B) glass_push_key(0x1B);
        else if (k >= 0x20 && k < 0x7F) glass_push_key((int)k);
        else if (k == '\t') glass_push_key('\t');
    }
}

@end

@implementation ExorGlassDelegate

- (BOOL)windowShouldClose:(NSWindow *)sender
{
    (void)sender;
    glass_request_close();
    /* Let AppKit dismiss the window while this click is still being
     * processed. Returning NO left the glass on screen after the
     * emulator stopped pumping events. */
    return YES;
}

- (void)windowWillClose:(NSNotification *)note
{
    (void)note;
    glass_request_close();
}

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender
{
    (void)sender;
    glass_request_close();
    return NSTerminateCancel;
}

- (void)quitGlass:(id)sender
{
    (void)sender;
    glass_request_close();
}

- (void)windowDidResize:(NSNotification *)note
{
    (void)note;
    [glass_view refresh];
}

- (void)windowDidEnterFullScreen:(NSNotification *)note
{
    (void)note;
    [glass_view refresh];
}

- (void)windowDidExitFullScreen:(NSNotification *)note
{
    (void)note;
    [glass_view refresh];
}

- (void)copyText:(id)sender
{
    (void)sender;
    glass_copy(1);
}

- (void)cutText:(id)sender
{
    (void)sender;
    glass_cut();
}

- (void)paste:(id)sender
{
    (void)sender;
    glass_paste_clipboard();
}

- (BOOL)validateMenuItem:(NSMenuItem *)item
{
    if (item.action == @selector(paste:)) {
        NSString *text = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
        return text.length > 0;
    }
    return YES;
}

@end

static void install_menu(void)
{
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    NSMenu *appMenu = [[NSMenu alloc] initWithTitle:@"EXORterm"];
    NSMenuItem *editItem = [[NSMenuItem alloc] init];
    NSMenu *edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    NSMenuItem *viewItem = [[NSMenuItem alloc] init];
    NSMenu *view = [[NSMenu alloc] initWithTitle:@"View"];
    NSMenuItem *full;
    [appMenu addItemWithTitle:@"Quit EXORterm" action:@selector(quitGlass:) keyEquivalent:@"q"];
    for (NSMenuItem *item in appMenu.itemArray) item.target = glass_del;
    appItem.submenu = appMenu;
    [bar addItem:appItem];
    [edit addItemWithTitle:@"Cut" action:@selector(cutText:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copyText:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    for (NSMenuItem *item in edit.itemArray) item.target = glass_del;
    editItem.submenu = edit;
    [bar addItem:editItem];
    full = [view addItemWithTitle:@"Enter Full Screen"
                           action:@selector(toggleFullScreen:)
                    keyEquivalent:@"f"];
    full.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;
    viewItem.submenu = view;
    [bar addItem:viewItem];
    [NSApp setMainMenu:bar];
}

int glass_plat_available(void)
{
    return 1;
}

int glass_plat_open(const char *title)
{
    NSRect content;
    if (glass_win) return 0;
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    glass_del = [[ExorGlassDelegate alloc] init];
    [NSApp setDelegate:glass_del];
    if (glass_is_vdg())
        content = NSMakeRect(0, 0, glass_vdg_width() * 2 + kPad * 2,
                             glass_vdg_height() * 2 + kPad * 2);
    else
        content = NSMakeRect(0, 0, glass_cols() * kCellW + kPad * 2, glass_rows() * kCellH + kPad * 2);
    glass_win = [[NSWindow alloc]
        initWithContentRect:content
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    glass_win.title = [NSString stringWithUTF8String:title ? title : "EXORterm"];
    glass_win.delegate = glass_del;
    glass_win.releasedWhenClosed = NO;
    glass_win.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    glass_win.contentMinSize = content.size;
    glass_win.backgroundColor = [NSColor colorWithCalibratedRed:0.02 green:0.08 blue:0.03 alpha:1];
    glass_view = [[ExorGlassView alloc] initWithFrame:content];
    glass_view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    glass_win.contentView = glass_view;
    [glass_win makeFirstResponder:glass_view];
    [glass_win center];
    install_brand(glass_win, title ? title : "EXORterm");
    install_menu();
    [glass_win makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp finishLaunching];
    /* finishLaunching can restore the Unix executable Dock icon. */
    install_brand_icon(brand_from_title(title ? title : "EXORterm"));
    return glass_win ? 0 : -1;
}

static void glass_flush_events(void)
{
    NSEvent *event;
    while ((event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                       untilDate:[NSDate distantPast]
                                          inMode:NSDefaultRunLoopMode
                                         dequeue:YES])) {
        [NSApp sendEvent:event];
    }
    [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                             beforeDate:[NSDate distantPast]];
}

void glass_plat_close(void)
{
    @autoreleasepool {
        NSWindow *win = glass_win;
        glass_win = nil;
        if (win) {
            [win orderOut:nil];
            win.delegate = nil;
            [win close];
        }
        glass_view = nil;
        glass_del = nil;
        vdg_rep = nil;
        glass_dirty = 0;
        /* This process never runs NSApp's run loop. Flush the close so
         * Window Server drops the glass before event pumping stops. */
        glass_flush_events();
    }
}

void glass_plat_pump(void)
{
    @autoreleasepool {
        if (!glass_win) return;
        glass_flush_events();
        /* updateWindows waits on Core Animation. Do it only when a frame
         * or a window event actually needs a redraw. */
        if (glass_dirty) {
            [NSApp updateWindows];
            glass_dirty = 0;
        }
    }
}

void glass_plat_redraw(void)
{
    if (!glass_view) return;
    [glass_view refresh];
    glass_dirty = 1;
}

void glass_plat_clipboard_set(const char *text)
{
    NSPasteboard *board = [NSPasteboard generalPasteboard];
    if (!text) return;
    [board clearContents];
    [board setString:[NSString stringWithUTF8String:text] forType:NSPasteboardTypeString];
}

char *glass_plat_clipboard_get(void)
{
    NSString *text = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
    const char *utf8;
    if (text.length == 0) return NULL;
    utf8 = text.UTF8String;
    return utf8 ? strdup(utf8) : NULL;
}
