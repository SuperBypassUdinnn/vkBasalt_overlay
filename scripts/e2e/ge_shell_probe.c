/*
 * ge_shell_probe.c - F-005 round 18: where does the XI2 raw payload live?
 *
 * Wine 11 dispatches GenericEvents and delivers WM_INPUT deltas while the
 * layer's XGetEventData hook sees ZERO raw-motion fetches. The remaining
 * source is the XEvent shell itself. This probe selects XI_RawMotion, fetches
 * events exactly like wine (XCheckIfEvent), and dumps:
 *   1. the raw bytes of the XEvent shell (bytes 0..72)
 *   2. the doubles the shell would yield at the XI2 wire offsets
 *   3. the XGetEventData cookie copy for comparison
 *
 * Build: gcc -o ge_shell_probe ge_shell_probe.c -lX11 -ldl
 * Usage: ./ge_shell_probe [seconds]
 */

#include <X11/Xlib.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* XI2 constants (stable ABI) */
#define XI_RawMotion 13
#define XCB_GE_GENERIC 35

typedef Bool (*XGetEventData_fn)(Display*, XGenericEventCookie*);
typedef void (*XFreeEventData_fn)(Display*, XGenericEventCookie*);

static Bool allPredicate(Display* d, XEvent* e, char* a)
{
    (void) d; (void) e; (void) a;
    return True;
}

static double nowSec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(int argc, char** argv)
{
    double duration = (argc > 1) ? atof(argv[1]) : 6.0;

    Display* d = XOpenDisplay(NULL);
    if (!d) { printf("no display\n"); return 1; }

    int xiOpcode = 0, evBase = 0, errBase = 0;
    if (!XQueryExtension(d, "XInputExtension", &xiOpcode, &evBase, &errBase))
    {
        printf("XI2 not available\n");
        return 1;
    }

    /* XISelectEvents(root, XI_RawMotion) via the wire: use libXi if present */
    void* xi = dlopen("libXi.so.6", RTLD_NOW);
    if (!xi) { printf("libXi missing\n"); return 1; }
    typedef int (*XISelectEvents_fn)(Display*, Window, void*, int);
    typedef int (*XIQueryVersion_fn)(Display*, int*, int*);
    XISelectEvents_fn pSelect = (XISelectEvents_fn) dlsym(xi, "XISelectEvents");
    XIQueryVersion_fn pVersion = (XIQueryVersion_fn) dlsym(xi, "XIQueryVersion");
    XGetEventData_fn pGet = (XGetEventData_fn) dlsym(xi, "XGetEventData");
    XFreeEventData_fn pFree = (XFreeEventData_fn) dlsym(xi, "XFreeEventData");
    if (!pSelect || !pGet || !pFree) { printf("XI symbols missing\n"); return 1; }

    int major = 2, minor = 2;
    if (!pVersion || pVersion(d, &major, &minor))
    {
        printf("XIQueryVersion failed\n");
        return 1;
    }
    printf("XI2 version %d.%d\n", major, minor);

    /* XIEventMask for XIAllDevices with XI_RawMotion (13) */
    struct XIMask { int deviceid; int mask_len; unsigned char* mask; } mask;
    unsigned char bits[2] = {0};
    bits[(XI_RawMotion) / 8] |= (1 << ((XI_RawMotion) % 8));
    mask.deviceid = 0; /* XIAllDevices */
    mask.mask_len = sizeof(bits);
    mask.mask = bits;

    Window root = DefaultRootWindow(d);
    int selected = pSelect(d, root, &mask, 1);
    printf("XISelectEvents(root, XI_RawMotion) = %d\n", selected);
    XSync(d, False);

    printf("move the pointer / generating synthetic motion...\n");
    double end = nowSec() + duration;
    int dumped = 0;
    XEvent ev;
    while (nowSec() < end)
    {
        while (XCheckIfEvent(d, &ev, allPredicate, NULL))
        {
            if (ev.type != XCB_GE_GENERIC)
                continue;

            /* 1. shell bytes */
            unsigned char* b = (unsigned char*) &ev;
            printf("SHELL: rt=%u ext=%u seq=%u len=%u | b8=%02x b9=%02x (evtype=%u) | "
                   "detail@16=%u | b22=%02x b23=%02x (vlen=%u) | flags@24=%u | "
                   "b36..39=%02x%02x%02x%02x | evtype@36=%u\n",
                   b[0], b[1], (unsigned) (b[2] | (b[3] << 8)),
                   (unsigned) (b[4] | (b[5] << 8) | (b[6] << 16) | ((unsigned) b[7] << 24)),
                   b[8], b[9], (unsigned) (b[8] | (b[9] << 8)),
                   (unsigned) (b[16] | (b[17] << 8) | (b[18] << 16) | ((unsigned) b[19] << 24)),
                   b[22], b[23], (unsigned) (b[22] | (b[23] << 8)),
                   (unsigned) (b[24] | (b[25] << 8) | (b[26] << 16) | ((unsigned) b[27] << 24)),
                   b[36], b[37], b[38], b[39],
                   (unsigned) (b[36] | (b[37] << 8) | (b[38] << 16) | ((unsigned) b[39] << 24)));

            /* 2. doubles at the wire value offsets (mask @36 for vlen=1) */
            double v40 = 0, v48 = 0;
            memcpy(&v40, b + 40, 8);
            memcpy(&v48, b + 48, 8);
            printf("  shell doubles: @40=%.3f @48=%.3f\n", v40, v48);

            /* 3. xcookie view */
            printf("  xcookie: extension=%d evtype=%d cookie=%u data=%p\n",
                   ev.xcookie.extension, ev.xcookie.evtype, ev.xcookie.cookie, ev.xcookie.data);

            /* 4. XGetEventData copy for comparison */
            if (pGet(d, (XGenericEventCookie*) &ev) && ev.xcookie.data)
            {
                unsigned char* r = (unsigned char*) ev.xcookie.data;
                double rv = 0;
                /* XIRawEvent: deviceid@48, valuators@64 (mask_len@64, mask@72, values@80), raw_values@88 */
                double* values = NULL;
                memcpy(&values, r + 80, sizeof(values));
                if (values) memcpy(&rv, values, 8);
                printf("  cookie copy: deviceid=%d values[0]=%.3f\n",
                       (int) (r[48] | (r[49] << 8) | (r[50] << 16) | ((unsigned) r[51] << 24)), rv);
                pFree(d, (XGenericEventCookie*) &ev);
            }
            else
            {
                printf("  cookie copy: (unavailable)\n");
            }

            fflush(stdout);
            if (++dumped >= 6)
                return 0;
        }
        /* nudge the pointer so the server emits raw motion */
        static int step = 0;
        char cmd[96];
        snprintf(cmd, sizeof(cmd),
                 "xdotool mousemove %d %d >/dev/null 2>&1",
                 950 + ((step % 2) ? 12 : -12), 540);
        if (system(cmd) != 0) { /* ignore */ }
        step++;
        usleep(50000);
    }

    printf("done, dumped=%d\n", dumped);
    return 0;
}
