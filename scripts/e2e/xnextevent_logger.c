/*
 * xnextevent_logger.c - LD_PRELOAD key-event logger for the E2E harness.
 *
 * Purpose: logs every XNextEvent-delivered key event that the HOST process
 * (vkcube --use_xlib, standing in for the game) actually receives, so the
 * harness measures the post-blocking event stream exactly as the game would
 * see it.
 *
 * Build: gcc -shared -fPIC -o xnextevent_logger.so xnextevent_logger.c -ldl
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

typedef int (*XNextEvent_fn)(Display*, XEvent*);

int XNextEvent(Display* display, XEvent* event_return)
{
    static XNextEvent_fn real = NULL;
    static FILE* log = NULL;
    if (!real)
        real = (XNextEvent_fn) dlsym(RTLD_NEXT, "XNextEvent");
    int result = real(display, event_return);
    if (!log)
    {
        const char* path = getenv("KEYLOG");
        log = fopen(path ? path : "/tmp/keylog.log", "a");
    }
    if (log && (event_return->type == KeyPress || event_return->type == KeyRelease))
    {
        fprintf(log, "%f KEY %s kc=%u\n", now_sec(),
                event_return->type == KeyPress ? "down" : "up",
                event_return->xkey.keycode);
        fflush(log);
    }
    return result;
}
