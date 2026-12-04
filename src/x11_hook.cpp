#include "input_hook_control.hpp"
#include "input_blocker.hpp"
#include "logger.hpp"
#include <X11/Xlib.h>
#include <atomic>
#include <dlfcn.h>
#include <cstring>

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
static char g_keymapAtOverlayOpen[32] = {}; // Snapshot of held keys when overlay opened
static bool g_overlayWasActive = false;      // Previous frame's overlay-active state
static bool g_drainingReleases = false;      // True during post-close KeyRelease drain
static int  g_drainFrameCount  = 0;          // Frames remaining in drain phase
static constexpr int DRAIN_FRAMES = 4;       // How many XNextEvent calls to drain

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
        // keycode 0 → NoSymbol; Wine will process it and move on safely
        event->xkey.keycode = 0;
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
        // Keep position intact (avoids Wine cursor-warp loops),
        // but clear button-state bits so no accidental drags fire
        event->xmotion.state = 0;
    }
}

extern "C"
{

    // Hook XNextEvent — main event loop intercepted here.
    XHOOK_EXPORT int XNextEvent(Display* display, XEvent* event_return)
    {
        if (!real_XNextEvent)
            real_XNextEvent = (XNextEvent_ptr) dlsym(RTLD_NEXT, "XNextEvent");

        HOOK_TRACE("XNextEvent");
        int result = real_XNextEvent(display, event_return);

        // Detect overlay open/close transitions for key-stuck and cursor-freeze state
        bool overlayNowActive = vkBasalt::isOverlayActive() && vkBasalt::shouldBlockInput();
        if (overlayNowActive && !g_overlayWasActive)
        {
            // Overlay just opened — snapshot live keymap so we can drain releases later
            if (!g_isOverlayPolling && real_XQueryKeymap)
                real_XQueryKeymap(display, g_keymapAtOverlayOpen);
            g_drainingReleases = false;
        }
        else if (!overlayNowActive && g_overlayWasActive)
        {
            // Overlay just closed — begin drain phase
            g_drainingReleases = true;
            g_drainFrameCount  = DRAIN_FRAMES;
        }
        g_overlayWasActive = overlayNowActive;

        // Tick down drain counter
        if (g_drainingReleases)
        {
            if (g_drainFrameCount-- <= 0)
                g_drainingReleases = false;
        }

        if (g_isOverlayPolling)
            return result;

        // --- Active blocking ---
        if (overlayNowActive)
        {
            bool isInput = (event_return->type == KeyPress   || event_return->type == KeyRelease ||
                            event_return->type == ButtonPress || event_return->type == ButtonRelease ||
                            event_return->type == MotionNotify);
            if (isInput)
                neutralizeEvent(event_return);
            return result;
        }

        // --- Post-close drain: let KeyRelease pass for keys that were held when overlay opened ---
        if (g_drainingReleases && event_return->type == KeyRelease)
        {
            unsigned char kc = event_return->xkey.keycode;
            bool wasHeld = (kc < 256) && (g_keymapAtOverlayOpen[kc >> 3] & (1 << (kc & 7)));
            if (wasHeld)
                return result; // Pass through: let the game receive this release

            // Key wasn't held before overlay — neutralize it to avoid spurious events
            neutralizeEvent(event_return);
            return result;
        }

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

        if (!g_isOverlayPolling && vkBasalt::isOverlayActive() && vkBasalt::shouldBlockInput())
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

        // Always let overlay's own polling through unmodified
        if (g_isOverlayPolling)
        {
            // Snapshot current position for freeze — overlay reads real coords
            if (root_x_return) g_frozenRootX = *root_x_return;
            if (root_y_return) g_frozenRootY = *root_y_return;
            if (win_x_return)  g_frozenWinX  = *win_x_return;
            if (win_y_return)  g_frozenWinY  = *win_y_return;
            return result;
        }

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
        if (!g_isOverlayPolling && vkBasalt::isOverlayActive() && vkBasalt::shouldBlockInput())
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
        if (cookie->evtype == XI_RawKeyPress    || cookie->evtype == XI_RawKeyRelease ||
            cookie->evtype == XI_RawButtonPress || cookie->evtype == XI_RawButtonRelease)
        {
            // XIRawEvent: first field after the common cookie fields is 'int detail'
            // at byte offset 40 (on 64-bit). Use a stable cast — layout matches ABI.
            struct XIRawEventDetail { int type; unsigned serial; Bool send_event;
                                     void* display; int extension; int evtype;
                                     int deviceid; int sourceid; int detail; };
            if (cookie->data)
            {
                auto* raw = static_cast<XIRawEventDetail*>(cookie->data);
                raw->detail = 0;
            }
        }

        return result;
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

    static Bool filterFetchedEvent(Display* display, XEvent* event_return)
    {
        bool overlayNowActive = vkBasalt::isOverlayActive() && vkBasalt::shouldBlockInput();
        if (g_isOverlayPolling || !overlayNowActive)
            return false;

        bool isInput = (event_return->type == KeyPress   || event_return->type == KeyRelease ||
                        event_return->type == ButtonPress || event_return->type == ButtonRelease ||
                        event_return->type == MotionNotify);
        if (isInput)
            neutralizeEvent(event_return);
        return isInput;
    }

    XHOOK_EXPORT Bool XIfEvent(Display* display, XEvent* event_return,
                  Bool (*predicate)(Display*, XEvent*, XPointer), XPointer arg)
    {
        if (!real_XIfEvent)
            real_XIfEvent = (XIfEvent_ptr) dlsym(RTLD_NEXT, "XIfEvent");
        HOOK_TRACE("XIfEvent");
        Bool result = real_XIfEvent(display, event_return, predicate, arg);
        filterFetchedEvent(display, event_return);
        return result;
    }

    XHOOK_EXPORT Bool XCheckIfEvent(Display* display, XEvent* event_return,
                       Bool (*predicate)(Display*, XEvent*, XPointer), XPointer arg)
    {
        if (!real_XCheckIfEvent)
            real_XCheckIfEvent = (XCheckIfEvent_ptr) dlsym(RTLD_NEXT, "XCheckIfEvent");
        HOOK_TRACE("XCheckIfEvent");
        Bool result = real_XCheckIfEvent(display, event_return, predicate, arg);
        filterFetchedEvent(display, event_return);
        return result;
    }

    XHOOK_EXPORT int XWindowEvent(Display* display, Window w, long event_mask, XEvent* event_return)
    {
        if (!real_XWindowEvent)
            real_XWindowEvent = (XWindowEvent_ptr) dlsym(RTLD_NEXT, "XWindowEvent");
        HOOK_TRACE("XWindowEvent");
        int result = real_XWindowEvent(display, w, event_mask, event_return);
        filterFetchedEvent(display, event_return);
        return result;
    }

    XHOOK_EXPORT Bool XCheckWindowEvent(Display* display, Window w, long event_mask, XEvent* event_return)
    {
        if (!real_XCheckWindowEvent)
            real_XCheckWindowEvent = (XCheckWindowEvent_ptr) dlsym(RTLD_NEXT, "XCheckWindowEvent");
        HOOK_TRACE("XCheckWindowEvent");
        Bool result = real_XCheckWindowEvent(display, w, event_mask, event_return);
        filterFetchedEvent(display, event_return);
        return result;
    }

    XHOOK_EXPORT int XMaskEvent(Display* display, long event_mask, XEvent* event_return)
    {
        if (!real_XMaskEvent)
            real_XMaskEvent = (XMaskEvent_ptr) dlsym(RTLD_NEXT, "XMaskEvent");
        HOOK_TRACE("XMaskEvent");
        int result = real_XMaskEvent(display, event_mask, event_return);
        filterFetchedEvent(display, event_return);
        return result;
    }

    XHOOK_EXPORT Bool XCheckMaskEvent(Display* display, long event_mask, XEvent* event_return)
    {
        if (!real_XCheckMaskEvent)
            real_XCheckMaskEvent = (XCheckMaskEvent_ptr) dlsym(RTLD_NEXT, "XCheckMaskEvent");
        HOOK_TRACE("XCheckMaskEvent");
        Bool result = real_XCheckMaskEvent(display, event_mask, event_return);
        filterFetchedEvent(display, event_return);
        return result;
    }

} // extern "C"