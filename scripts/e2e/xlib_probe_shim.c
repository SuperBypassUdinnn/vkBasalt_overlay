/*
 * xlib_probe_shim.c - E2E probe shim for input blocking analysis.
 *
 * Purpose:
 *   Loaded via LD_PRELOAD *after* libvkbasalt-overlay.so, it records exactly what the
 *   host process (vkcube standing in for a game) sees from Xlib: the key map returned by
 *   XQueryKeymap (the path Wine's GetAsyncKeyState polling uses) and the event stream
 *   returned by XNextEvent (core + XI2 generic events). It sits in the game's shoes:
 *   whatever it logs is what a game would receive.
 *
 * Data & Logic Flow:
 *   XQueryKeymap -> diff against previous snapshot -> append "KEYMAP <keys>" line to
 *   $XPROBE_LOG. XNextEvent -> after calling the real function, append "EVENT <type>
 *   <keycode/button>" lines to the same log. RTLD_NEXT chains to the real libX11 (or to
 *   libvkbasalt-overlay.so when it interposes ahead of us), so the shim observes the
 *   post-filter stream.
 *
 * Key Components:
 *   - XQueryKeymap / XNextEvent interpositions (RTLD_NEXT).
 *   - Log file path from $XPROBE_LOG (default /tmp/xlib_probe.log), line-buffered.
 *
 * Build: gcc -shared -fPIC -o xlib_probe_shim.so xlib_probe_shim.c -ldl
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>

static FILE* probe_log(void)
{
    static FILE* f = NULL;
    if (!f)
    {
        const char* path = getenv("XPROBE_LOG");
        f = fopen(path ? path : "/tmp/xlib_probe.log", "a");
    }
    return f;
}

static void log_line(const char* fmt, ...)
{
    FILE* f = probe_log();
    if (!f)
        return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fflush(f);
}

typedef int (*XQueryKeymap_fn)(Display*, char[32]);
typedef int (*XNextEvent_fn)(Display*, XEvent*);

int XQueryKeymap(Display* display, char keys_return[32])
{
    static XQueryKeymap_fn real = NULL;
    static char prev[32] = {0};
    static int prev_valid = 0;

    if (!real)
        real = (XQueryKeymap_fn) dlsym(RTLD_NEXT, "XQueryKeymap");
    int result = real(display, keys_return);

    if (prev_valid && memcmp(prev, keys_return, 32) != 0)
    {
        for (int kc = 1; kc < 256; kc++)
        {
            int was = (prev[kc >> 3] >> (kc & 7)) & 1;
            int now = (keys_return[kc >> 3] >> (kc & 7)) & 1;
            if (was != now)
                log_line("KEYMAP kc=%d %s", kc, now ? "down" : "up");
        }
    }
    memcpy(prev, keys_return, 32);
    prev_valid = 1;
    return result;
}

int XNextEvent(Display* display, XEvent* event_return)
{
    static XNextEvent_fn real = NULL;
    if (!real)
        real = (XNextEvent_fn) dlsym(RTLD_NEXT, "XNextEvent");
    int result = real(display, event_return);

    switch (event_return->type)
    {
    case KeyPress:
    case KeyRelease:
        log_line("EVENT %s kc=%d", event_return->type == KeyPress ? "KeyPress" : "KeyRelease",
                 event_return->xkey.keycode);
        break;
    case ButtonPress:
    case ButtonRelease:
        log_line("EVENT %s btn=%d",
                 event_return->type == ButtonPress ? "ButtonPress" : "ButtonRelease",
                 event_return->xbutton.button);
        break;
    case MotionNotify:
        log_line("EVENT Motion x=%d y=%d", event_return->xmotion.x_root,
                 event_return->xmotion.y_root);
        break;
    default:
        if (event_return->type == 35) /* GenericEvent: XI2 raw etc. */
            log_line("EVENT GenericEvent ext=%d evtype=%d",
                     event_return->xgeneric.extension, event_return->xgeneric.evtype);
        break;
    }
    return result;
}
