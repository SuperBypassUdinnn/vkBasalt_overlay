#include "input_hook_control.hpp"
#include "input_blocker.hpp"
#include "logger.hpp"
#include <X11/Xlib.h>
#include <atomic>
#include <dlfcn.h>
#include <cstring>
#include <sys/syscall.h>
#include <unistd.h>

// F-005 diagnostics: per-hook invocation counters (throttled log). They prove
// whether the game's (wine's) Xlib calls actually flow through the interposed
// hooks, or bypass them entirely.
// Xlib hooks must be EXPORTED to interpose the game's calls: the library is
// built with gnu_symbol_visibility='hidden', so every hook needs default
// visibility (F-005 defect D4 - without this, wine binds libX11 directly and
// blocking is inert).
#define XHOOK_EXPORT __attribute__((visibility("default")))

#define HOOK_TRACE(name)                                                                  \
    do                                                                                    \
    {                                                                                     \
        static std::atomic<uint64_t> s_hook_calls{0};                                     \
        uint64_t n = ++s_hook_calls;                                                      \
        if (n == 1 || n % 500 == 0)                                                       \
            vkBasalt::Logger::debug(std::string("x11_hook ") + name + " calls=" +         \
                                    std::to_string(n) + " blocking=" +                    \
                                    (vkBasalt::isInputBlocked() ? "yes" : "no"));         \
    } while (0)

// XI2 event type constants - stable ABI values, no XInput2.h needed
// Source: https://gitlab.freedesktop.org/xorg/proto/xorgproto/-/blob/master/include/X11/extensions/XI2.h
static constexpr int XI_RawKeyPress     = 17;
static constexpr int XI_RawKeyRelease   = 18;
static constexpr int XI_RawButtonPress  = 15;
static constexpr int XI_RawButtonRelease = 16;
static constexpr int XI_RawMotion       = 13;

// Forward declarations - no includes needed to avoid X11 macro pollution
namespace vkBasalt {
    bool isOverlayActive();
    bool shouldBlockInput();
}

// Pointer ke fungsi asli X11
typedef int  (*XNextEvent_ptr)(Display*, XEvent*);
typedef int  (*XPeekEvent_ptr)(Display*, XEvent*);
typedef Bool (*XQueryPointer_ptr)(Display*, Window, Window*, Window*, int*, int*, int*, int*, unsigned int*);
typedef int  (*XQueryKeymap_ptr)(Display*, char[32]);
typedef int  (*XGrabPointer_ptr)(Display*, Window, Bool, unsigned int, int, int, Window, Cursor, Time);
typedef int  (*XGrabKeyboard_ptr)(Display*, Window, Bool, int, int, Time);
typedef Bool (*XGetEventData_ptr)(Display*, XGenericEventCookie*);
typedef void (*XFreeEventData_ptr)(Display*, XGenericEventCookie*);

static XNextEvent_ptr      real_XNextEvent      = nullptr;
static XPeekEvent_ptr      real_XPeekEvent      = nullptr;
static XQueryPointer_ptr   real_XQueryPointer   = nullptr;
static XQueryKeymap_ptr    real_XQueryKeymap    = nullptr;
static XGrabPointer_ptr    real_XGrabPointer    = nullptr;
static XGrabKeyboard_ptr   real_XGrabKeyboard   = nullptr;
static XGetEventData_ptr   real_XGetEventData   = nullptr;
static XFreeEventData_ptr  real_XFreeEventData  = nullptr;

// Thread-local flag to indicate if we (overlay code) are polling input
// If true, we bypass our own hooks to allow the overlay to read input
static thread_local bool g_isOverlayPolling = false;

namespace vkBasalt
{
    void beginOverlayPolling()
    {
        g_isOverlayPolling = true;
    }

    void endOverlayPolling()
    {
        g_isOverlayPolling = false;
    }
}

// --- Fase 2.1: Key-stuck prevention ---
// When the overlay opens, some keys may already be physically held (e.g. the user
// was walking with W). If we discard the subsequent KeyRelease while the overlay is
// open, the game will think that key is pressed forever.
//
// Fix: snapshot the live keymap when the overlay becomes active. When the overlay
// closes, we let KeyRelease events for those keys pass through unblocked for one
// "drain" cycle so the game can process them normally.
static bool g_overlayWasActive = false;      // Previous frame's overlay-active state
// --- Fase 2.3: Cursor position freeze ---
// When the overlay is active, we return a frozen cursor position to the game so
// the camera does not drift. The overlay itself gets the real position via the
// g_isOverlayPolling bypass.
static int  g_frozenRootX = 0, g_frozenRootY = 0; // Last known position before overlay opened
static int  g_frozenWinX  = 0, g_frozenWinY  = 0;

// Zero out input event payload so the game processes a "null" event harmlessly.
// We intentionally DO NOT change event->type — mutating it to ClientMessage
// corrupts Wine's event state machine and causes stuck keys / input deadlocks.
void neutralizeEvent(XEvent* event)
{
    if (event->type == KeyPress || event->type == KeyRelease)
    {
        // Remap to keycode 255 (unmapped in X): keycode 0 proved UNSAFE - wine's
        // XkbKeycodeToKeysym(0) reads out of bounds and produced real keysyms
        // (F-005 round 8: the game still reacted to "neutralized" events).
        event->xkey.keycode = 255;
        event->xkey.state   = 0;
    }
    else if (event->type == ButtonPress || event->type == ButtonRelease)
    {
        // button 0 is not a real button; Wine will ignore it
        event->xbutton.button = 0;
        event->xbutton.state  = 0;
    }
    else if (event->type == MotionNotify)
    {
        // Clear button-state bits and FREEZE the position to the
        // overlay-open snapshot - relative-delta cameras would otherwise
        // keep rotating from consecutive motion events (F-005 round 6).
        event->xmotion.state = 0;
        event->xmotion.x_root = g_frozenRootX;
        event->xmotion.y_root = g_frozenRootY;
        event->xmotion.x = g_frozenWinX;
        event->xmotion.y = g_frozenWinY;
    }
}

extern "C"
{

    // Shared post-processing for every fetched event (called by all event hooks).
    // - On overlay open: snapshot the live keymap (keys held at open).
    // - While blocking: presses are neutralized; KeyReleases of keys that were held
    //   at open PASS THROUGH once, so the game clears its key state (no stuck keys,
    //   F-005 issue 4). Everything else is neutralized.
    // - No post-close drain needed: releases already flowed through while open.
    static void postProcessFetchedEvent(Display* display, XEvent* event_return, const char* via)
    {
        bool overlayNowActive = vkBasalt::isInputBlocked();
        if (overlayNowActive && !g_overlayWasActive)
        {
            Window r, c;
            int rx, ry, wx, wy;
            unsigned int msk;
            if (real_XQueryPointer &&
                real_XQueryPointer(display, DefaultRootWindow(display),
                                   &r, &c, &rx, &ry, &wx, &wy, &msk))
            {
                g_frozenRootX = rx;
                g_frozenRootY = ry;
                g_frozenWinX = wx;
                g_frozenWinY = wy;
            }
        }
        g_overlayWasActive = overlayNowActive;

        if (g_isOverlayPolling || !overlayNowActive)
            return;

        // F-005 diagnostics: log what the game's event stream actually carries
        // while blocking is active (keys always, motion sampled).
        static std::atomic<uint64_t> s_evtSeen{0};
        uint64_t seen = ++s_evtSeen;
        bool isGen = (event_return->type == 35); // GenericEvent (XI2 raw)
        bool isKeyEvt = (event_return->type == KeyPress || event_return->type == KeyRelease);
        if (isKeyEvt || seen % 300 == 1)
        {
            std::string extra;
            if (isGen && event_return->xcookie.data)
                extra = " rawdetail=" + std::to_string(
                    static_cast<int*>(event_return->xcookie.data)[12]); // XIRawEvent.detail @48
            vkBasalt::Logger::debug(
                "evt t=" + std::to_string(event_return->type) +
                " ev=" + std::to_string(event_return->xcookie.evtype) +
                " kc=" + std::to_string(event_return->xkey.keycode) +
                " via=" + via +
                " bypass=" + (g_isOverlayPolling ? "1" : "0") +
                " vis=" + (vkBasalt::isOverlayActive() ? "1" : "0") +
                " blk=" + (vkBasalt::isInputBlocked() ? "1" : "0") +
                " tid=" + std::to_string((unsigned long) syscall(SYS_gettid)) + extra);
        }

        switch (event_return->type)
        {
        // Key/button RELEASES always pass with their real keycode: a release can
        // only clear the game's key state, never set it (F-005 round 11 - the
        // at-open keymap snapshot was racy and neutralized the W release, which
        // stuck the key). Presses and motion are neutralized.
        case KeyRelease:
        case ButtonRelease:
            return;
        case KeyPress:
        case ButtonPress:
        case MotionNotify:
            neutralizeEvent(event_return);
            {
                // F-005 diagnostics: verify the coordinate freeze actually applies
                // to the motion events wine receives (round 13 - the camera leak).
                static std::atomic<uint64_t> s_mot{0};
                uint64_t n = ++s_mot;
                if (n == 1 || n % 50 == 0)
                    vkBasalt::Logger::debug(
                        "evt motion via=" + std::string(via) +
                        " x_root=" + std::to_string(event_return->xmotion.x_root) +
                        " y_root=" + std::to_string(event_return->xmotion.y_root) +
                        " frozen=(" + std::to_string(g_frozenRootX) + "," +
                        std::to_string(g_frozenRootY) + ")");
            }
            return;
        default:
            return;
        }
    }

    // Hook XNextEvent — one of the event-fetch entry points; see postProcessFetchedEvent.
    XHOOK_EXPORT int XNextEvent(Display* display, XEvent* event_return)
    {
        if (!real_XNextEvent)
            real_XNextEvent = (XNextEvent_ptr) dlsym(RTLD_NEXT, "XNextEvent");

        HOOK_TRACE("XNextEvent");
        int result;
        do
        {
            result = real_XNextEvent(display, event_return);
            postProcessFetchedEvent(display, event_return, "XNextEvent");
        } while (vkBasalt::isInputBlocked() && event_return->type == MotionNotify);
        return result;
    }

    // Hook XPeekEvent
    XHOOK_EXPORT int XPeekEvent(Display* display, XEvent* event_return)
    {
        if (!real_XPeekEvent)
        {
            real_XPeekEvent = (XPeekEvent_ptr) dlsym(RTLD_NEXT, "XPeekEvent");
        }

        int result = real_XPeekEvent(display, event_return);

        if (!g_isOverlayPolling && vkBasalt::isInputBlocked())
        {
            bool isInput = (event_return->type == KeyPress || event_return->type == KeyRelease || 
                           event_return->type == ButtonPress || event_return->type == ButtonRelease || 
                           event_return->type == MotionNotify);

            if (isInput)
            {
                neutralizeEvent(event_return);
            }
        }
        return result;
    }

    // Hook XQueryPointer — Wine/Proton polls mouse position and button state here.
    // When overlay is active:
    //   - Button state is zeroed (game sees no buttons pressed)
    //   - Cursor position is frozen to the snapshot taken at overlay-open time
    //     so the camera does not drift while the user moves the mouse over the UI.
    // The overlay itself bypasses this via g_isOverlayPolling and gets real coords.
    XHOOK_EXPORT Bool XQueryPointer(Display* display, Window w, Window* root_return, Window* child_return,
                       int* root_x_return, int* root_y_return, int* win_x_return, int* win_y_return,
                       unsigned int* mask_return)
    {
        if (!real_XQueryPointer)
            real_XQueryPointer = (XQueryPointer_ptr) dlsym(RTLD_NEXT, "XQueryPointer");

        HOOK_TRACE("XQueryPointer");
        Bool result = real_XQueryPointer(display, w, root_return, child_return,
                                         root_x_return, root_y_return, win_x_return, win_y_return,
                                         mask_return);

        // Always let overlay's own polling through unmodified. The freeze
        // snapshot is captured once at overlay-open and stays fixed while the
        // overlay is open, so the game sees a motionless pointer.
        if (g_isOverlayPolling)
            return result;

        if (!vkBasalt::isOverlayActive() || !vkBasalt::shouldBlockInput())
            return result;

        // Zero button state — no accidental clicks reach the game
        if (mask_return)
            *mask_return &= ~(Button1Mask | Button2Mask | Button3Mask | Button4Mask | Button5Mask);

        // Freeze cursor position — prevents camera drift
        if (root_x_return) *root_x_return = g_frozenRootX;
        if (root_y_return) *root_y_return = g_frozenRootY;
        if (win_x_return)  *win_x_return  = g_frozenWinX;
        if (win_y_return)  *win_y_return  = g_frozenWinY;

        return result;
    }

    // Hook XQueryKeymap - Wine/Proton polls keyboard state with this
    XHOOK_EXPORT int XQueryKeymap(Display* display, char keys_return[32])
    {
        if (!real_XQueryKeymap)
        {
            real_XQueryKeymap = (XQueryKeymap_ptr) dlsym(RTLD_NEXT, "XQueryKeymap");
        }

        HOOK_TRACE("XQueryKeymap");
        int result = real_XQueryKeymap(display, keys_return);

        // Block all keyboard state when overlay is active and wants input
        // BYPASS: Allow if g_isOverlayPolling is true
        if (!g_isOverlayPolling && vkBasalt::isInputBlocked())
        {
            // Zero out entire keymap - no keys pressed
            memset(keys_return, 0, 32);
        }

        return result;
    }

    // Hook XGrabPointer - Prevent game from grabbing pointer when overlay is active
    XHOOK_EXPORT int XGrabPointer(Display* display, Window grab_window, Bool owner_events,
                     unsigned int event_mask, int pointer_mode, int keyboard_mode,
                     Window confine_to, Cursor cursor, Time time)
    {
        if (!real_XGrabPointer)
        {
            real_XGrabPointer = (XGrabPointer_ptr) dlsym(RTLD_NEXT, "XGrabPointer");
        }

        // Block grab attempts when overlay is active
        // BYPASS: Allow if g_isOverlayPolling is true (if overlay ever tries to grab)
        if (!g_isOverlayPolling && vkBasalt::isOverlayActive())
        {
            return GrabSuccess; // Pretend it succeeded but don't actually grab
        }

        return real_XGrabPointer(display, grab_window, owner_events, event_mask,
                                  pointer_mode, keyboard_mode, confine_to, cursor, time);
    }

    // Hook XGrabKeyboard - Prevent game from grabbing keyboard when overlay is active
    XHOOK_EXPORT int XGrabKeyboard(Display* display, Window grab_window, Bool owner_events,
                      int pointer_mode, int keyboard_mode, Time time)
    {
        if (!real_XGrabKeyboard)
        {
            real_XGrabKeyboard = (XGrabKeyboard_ptr) dlsym(RTLD_NEXT, "XGrabKeyboard");
        }

        // Block grab attempts when overlay is active
        // BYPASS: Allow if g_isOverlayPolling is true
        if (!g_isOverlayPolling && vkBasalt::isOverlayActive())
        {
            return GrabSuccess; // Pretend it succeeded but don't actually grab
        }

        return real_XGrabKeyboard(display, grab_window, owner_events,
                                   pointer_mode, keyboard_mode, time);
    }

    // Hook XGetEventData — blocks XI2 raw scroll/key events reaching the game.
    // This covers the path that XNextEvent alone cannot intercept:
    //   XNextEvent → returns GenericEvent shell (no payload)
    //   XGetEventData → fetches XI2 raw event data (scroll, raw key, raw motion)
    // By zeroing the detail field here, the game receives a valid-but-empty event.
    XHOOK_EXPORT Bool XGetEventData(Display* display, XGenericEventCookie* cookie)
    {
        if (!real_XGetEventData)
            real_XGetEventData = (XGetEventData_ptr) dlsym(RTLD_NEXT, "XGetEventData");

        HOOK_TRACE("XGetEventData");
        Bool result = real_XGetEventData(display, cookie);

        if (!result || !cookie)
            return result;

        // Allow the overlay's own polling to pass through unmodified
        if (g_isOverlayPolling)
            return result;

        if (!vkBasalt::isOverlayActive() || !vkBasalt::shouldBlockInput())
            return result;

        // XI2 raw events: zero the detail (button/key number).
        // The cookie->data layout begins with type+sendEvent+serial+display+extension+evtype+deviceid+sourceid+detail.
        // Offsetting to 'detail' via the struct is safe here because we only zero one int.
        // Zero PRESSES only: releases pass through so the game's raw-input
        // state clears when keys are let go while the overlay is open.
        if ((cookie->evtype == XI_RawKeyPress || cookie->evtype == XI_RawButtonPress) &&
            cookie->evtype != XI_RawMotion)
        {
            // XIRawEvent: 'detail' sits at byte offset 40 (on 64-bit); a stable
            // cast - layout matches ABI.
            struct XIRawEventDetail { int type; unsigned serial; Bool send_event;
                                     void* display; int extension; int evtype;
                                     int deviceid; int sourceid; int detail; };
            if (cookie->data)
            {
                auto* raw = static_cast<XIRawEventDetail*>(cookie->data);
                raw->detail = 0;
            }
        }
        else if (cookie->evtype == XI_RawMotion)
        {
            // Raw motion: zero the valuator values - relative-delta cameras
            // (Wine Raw Input) read these. values[] is allocated by Xlib right
            // after the XIRawEvent struct; mask_len covers the axis count.
            struct XIRawEventFull { int type; unsigned long serial; Bool send_event;
                                    void* display; int extension; int evtype;
                                    int deviceid; int sourceid; int detail;
                                    unsigned long time; int flags; int mask_len;
                                    void* mask; double* values; };
            if (cookie->data)
            {
                auto* raw = static_cast<XIRawEventFull*>(cookie->data);
                if (raw->values && raw->mask_len > 0)
                {
                    for (int i = 0; i < raw->mask_len * 8; i++)
                        raw->values[i] = 0.0;
                }
            }
        }

        return result;
    }

    // Hook XWarpPointer — the game warps the cursor to the window center every
    // frame; while the overlay is open we no-op it so the overlay keeps a
    // usable mouse position.
    typedef int (*XWarpPointer_ptr)(Display*, Window, Window, int, int,
                                    unsigned int, unsigned int, int, int);
    static XWarpPointer_ptr real_XWarpPointer = nullptr;

    XHOOK_EXPORT int XWarpPointer(Display* display, Window src_w, Window dest_w,
                                  int src_x, int src_y, unsigned int src_width,
                                  unsigned int src_height, int dest_x, int dest_y)
    {
        if (!real_XWarpPointer)
            real_XWarpPointer = (XWarpPointer_ptr) dlsym(RTLD_NEXT, "XWarpPointer");
        HOOK_TRACE("XWarpPointer");
        if (!g_isOverlayPolling && vkBasalt::isInputBlocked())
            return 1; // Success - pointer stays where the user put it
        return real_XWarpPointer(display, src_w, dest_w, src_x, src_y,
                                 src_width, src_height, dest_x, dest_y);
    }

    // Hook XFreeEventData — passthrough; required to balance the hook above.
    XHOOK_EXPORT void XFreeEventData(Display* display, XGenericEventCookie* cookie)
    {
        if (!real_XFreeEventData)
            real_XFreeEventData = (XFreeEventData_ptr) dlsym(RTLD_NEXT, "XFreeEventData");

        real_XFreeEventData(display, cookie);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////
    // Event-fetch family hooks (F-005 round 3).
    //
    // This wine build reads its event queue through XIfEvent (confirmed via
    // LD_DEBUG=bindings in the real Genshin process: XIfEvent is bound, while
    // XNextEvent/XQueryKeymap/XQueryPointer are never resolved by wine). Without
    // these hooks the blocking state never sees the game's input.
    //
    // All of them share the XNextEvent post-processing: neutralize input events
    // while the overlay is active (motion position frozen to the overlay-open
    // snapshot so relative-delta cameras stop).

    typedef Bool (*XIfEvent_ptr)(Display*, XEvent*, Bool (*)(Display*, XEvent*, XPointer), XPointer);
    typedef Bool (*XCheckIfEvent_ptr)(Display*, XEvent*, Bool (*)(Display*, XEvent*, XPointer), XPointer);
    typedef int  (*XWindowEvent_ptr)(Display*, Window, long, XEvent*);
    typedef Bool (*XCheckWindowEvent_ptr)(Display*, Window, long, XEvent*);
    typedef int  (*XMaskEvent_ptr)(Display*, long, XEvent*);
    typedef Bool (*XCheckMaskEvent_ptr)(Display*, long, XEvent*);

    static XIfEvent_ptr           real_XIfEvent           = nullptr;
    static XCheckIfEvent_ptr      real_XCheckIfEvent      = nullptr;
    static XWindowEvent_ptr       real_XWindowEvent       = nullptr;
    static XCheckWindowEvent_ptr  real_XCheckWindowEvent  = nullptr;
    static XMaskEvent_ptr         real_XMaskEvent         = nullptr;
    static XCheckMaskEvent_ptr    real_XCheckMaskEvent    = nullptr;

    static void filterFetchedEvent(Display* display, XEvent* event_return, const char* via)
    {
        postProcessFetchedEvent(display, event_return, via);
    }

    XHOOK_EXPORT Bool XIfEvent(Display* display, XEvent* event_return,
                  Bool (*predicate)(Display*, XEvent*, XPointer), XPointer arg)
    {
        if (!real_XIfEvent)
            real_XIfEvent = (XIfEvent_ptr) dlsym(RTLD_NEXT, "XIfEvent");
        HOOK_TRACE("XIfEvent");
        Bool result;
        do
        {
            result = real_XIfEvent(display, event_return, predicate, arg);
            filterFetchedEvent(display, event_return, "XIfEvent");
        } while (vkBasalt::isInputBlocked() && event_return->type == MotionNotify);
        return result;
    }

    XHOOK_EXPORT Bool XCheckIfEvent(Display* display, XEvent* event_return,
                       Bool (*predicate)(Display*, XEvent*, XPointer), XPointer arg)
    {
        if (!real_XCheckIfEvent)
            real_XCheckIfEvent = (XCheckIfEvent_ptr) dlsym(RTLD_NEXT, "XCheckIfEvent");
        HOOK_TRACE("XCheckIfEvent");
        Bool result;
        do
        {
            result = real_XCheckIfEvent(display, event_return, predicate, arg);
            filterFetchedEvent(display, event_return, "XCheckIfEvent");
        } while (result && vkBasalt::isInputBlocked() && event_return->type == MotionNotify);
        return result;
    }

    XHOOK_EXPORT int XWindowEvent(Display* display, Window w, long event_mask, XEvent* event_return)
    {
        if (!real_XWindowEvent)
            real_XWindowEvent = (XWindowEvent_ptr) dlsym(RTLD_NEXT, "XWindowEvent");
        HOOK_TRACE("XWindowEvent");
        int result;
        do
        {
            result = real_XWindowEvent(display, w, event_mask, event_return);
            filterFetchedEvent(display, event_return, "XWindowEvent");
        } while (vkBasalt::isInputBlocked() && event_return->type == MotionNotify);
        return result;
    }

    XHOOK_EXPORT Bool XCheckWindowEvent(Display* display, Window w, long event_mask, XEvent* event_return)
    {
        if (!real_XCheckWindowEvent)
            real_XCheckWindowEvent = (XCheckWindowEvent_ptr) dlsym(RTLD_NEXT, "XCheckWindowEvent");
        HOOK_TRACE("XCheckWindowEvent");
        Bool result;
        do
        {
            result = real_XCheckWindowEvent(display, w, event_mask, event_return);
            filterFetchedEvent(display, event_return, "XCheckWindowEvent");
        } while (result && vkBasalt::isInputBlocked() && event_return->type == MotionNotify);
        return result;
    }

    XHOOK_EXPORT int XMaskEvent(Display* display, long event_mask, XEvent* event_return)
    {
        if (!real_XMaskEvent)
            real_XMaskEvent = (XMaskEvent_ptr) dlsym(RTLD_NEXT, "XMaskEvent");
        HOOK_TRACE("XMaskEvent");
        int result;
        do
        {
            result = real_XMaskEvent(display, event_mask, event_return);
            filterFetchedEvent(display, event_return, "XMaskEvent");
        } while (vkBasalt::isInputBlocked() && event_return->type == MotionNotify);
        return result;
    }

    XHOOK_EXPORT Bool XCheckMaskEvent(Display* display, long event_mask, XEvent* event_return)
    {
        if (!real_XCheckMaskEvent)
            real_XCheckMaskEvent = (XCheckMaskEvent_ptr) dlsym(RTLD_NEXT, "XCheckMaskEvent");
        HOOK_TRACE("XCheckMaskEvent");
        Bool result;
        do
        {
            result = real_XCheckMaskEvent(display, event_mask, event_return);
            filterFetchedEvent(display, event_return, "XCheckMaskEvent");
        } while (result && vkBasalt::isInputBlocked() && event_return->type == MotionNotify);
        return result;
    }

} // extern "C"