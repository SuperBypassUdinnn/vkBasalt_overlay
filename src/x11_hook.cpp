#include "hooks_api.hpp"
#include "input_blocker.hpp"
#include "logger.hpp"
#include <X11/Xlib.h>
#include <xcb/xcb.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <fcntl.h>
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
                                    (inputBlockedNow() ? "yes" : "no") + " pid=" +        \
                                    std::to_string((unsigned long) getpid()));   \
    } while (0)

// XI2 event type constants - stable ABI values, no XInput2.h needed
// Source: https://gitlab.freedesktop.org/xorg/proto/xorgproto/-/blob/master/include/X11/extensions/XI2.h
static constexpr int XI_RawKeyPress     = 17;
static constexpr int XI_RawKeyRelease   = 18;
static constexpr int XI_RawButtonPress  = 15;
static constexpr int XI_RawButtonRelease = 16;
static constexpr int XI_RawMotion       = 13;

// Overlay-active state, pushed from the layer via
// vkbasalt_hooks_set_overlay_active (the layer and this hooks library are
// separate shared objects since F-006 - no direct layer calls from here).
namespace vkBasalt {
    static std::atomic<bool> s_overlayActive{false};
    bool isOverlayActive()
    {
        return s_overlayActive.load(std::memory_order_relaxed);
    }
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
// If true, we bypass our own hooks to allow the overlay to read input.
// Toggled through the C boundary API (vkbasalt_hooks_*_overlay_polling, F-006).
static thread_local bool g_isOverlayPolling = false;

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

// F-005 round 19f: the overlay's virtual cursor, fed from the PRE-freeze
// coordinates of the core motion events. Under XWayland pointer-lock the
// server cursor is pinned (XQueryPointer is static) but the synthetic motion
// events carry moving coordinates. Written by the event-pump thread, read by
// the overlay render thread.
static std::atomic<double> g_overlayCursorX{0.0};
static std::atomic<double> g_overlayCursorY{0.0};
static std::atomic<bool> g_overlayCursorValid{false};


// F-005 round 19: the effective blocking gate - the local overlay state OR
// the state published by the overlay instance in another process. wine's
// desktop thread (explorer.exe) pumps root-window/raw events with its OWN
// layer instance, whose local state is always false, so it forwarded real
// mouse deltas into the session while the game-side hooks blocked perfectly
// (the camera leak). Instances that block via the shared state adopt the
// publisher's frozen snapshot so every instance freezes to the same point.
static bool inputBlockedNow()
{
    if (vkBasalt::isInputBlocked())
        return true;

    int sx = 0, sy = 0;
    if (vkBasalt::sharedBlockingState(&sx, &sy))
    {
        g_frozenRootX = sx;
        g_frozenRootY = sy;
        g_frozenWinX = sx;
        g_frozenWinY = sy;
        return true;
    }
    return false;
}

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

    // Forward declaration: the XI2 raw wire-body neutralizer is defined with
    // the xcb hooks below and shared by the Xlib shell path (F-005 round 18).
    static void neutralizeXcbRawBody(unsigned char* buf, size_t cap);

    // Shared post-processing for every fetched event (called by all event hooks).
    // - On overlay open: snapshot the live keymap (keys held at open).
    // - While blocking: presses are neutralized; KeyReleases of keys that were held
    //   at open PASS THROUGH once, so the game clears its key state (no stuck keys,
    //   F-005 issue 4). Everything else is neutralized.
    // - No post-close drain needed: releases already flowed through while open.
    static void postProcessFetchedEvent(Display* display, XEvent* event_return, const char* via)
    {
        bool overlayNowActive = inputBlockedNow();
        bool localOverlayState = vkBasalt::isInputBlocked();
        if (overlayNowActive && !g_overlayWasActive && localOverlayState)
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
                " blk=" + (inputBlockedNow() ? "1" : "0") +
                " tid=" + std::to_string((unsigned long) syscall(SYS_gettid)) + extra);
        }

        switch (event_return->type)
        {
        // GenericEvent - F-005 round 18: this wine reads the XI2 raw payload
        // directly from the shell wire body (2254 GEs dispatched while the
        // XGetEventData hook counted ZERO raw-motion fetches; WM_INPUT flowed
        // at 200/s with no core motion dispatched). Neutralize the wire body
        // exactly like the xcb path. Self-gating: on the wire, byte 1 is the
        // extension opcode (nonzero); in the xcookie view it is 0, so the
        // mangled cookie shell can never match.
        case 35:
        {
            auto* b = reinterpret_cast<unsigned char*>(event_return);
            uint16_t evtype = (uint16_t) b[8] | ((uint16_t) b[9] << 8);
            bool rawType = (evtype == XI_RawMotion || evtype == XI_RawButtonPress ||
                            evtype == XI_RawButtonRelease || evtype == XI_RawKeyPress ||
                            evtype == XI_RawKeyRelease);
            uint32_t length = 0;
            std::memcpy(&length, b + 4, sizeof(length));
            uint16_t deviceid = (uint16_t) b[10] | ((uint16_t) b[11] << 8);
            bool looksLikeWire = b[1] != 0 && rawType &&
                                 deviceid >= 1 && deviceid <= 40 &&
                                 length >= 1 && length <= 40;

            if (looksLikeWire)
            {
                double pre = 0;
                std::memcpy(&pre, b + 40, 8);
                neutralizeXcbRawBody(b, sizeof(XEvent));
                static std::atomic<uint64_t> s_shellGe{0};
                uint64_t n = ++s_shellGe;
                if (evtype == XI_RawMotion || n == 1 || n % 200 == 0)
                    vkBasalt::Logger::debug(
                        "evt shellge evtype=" + std::to_string(evtype) +
                        " deviceid=" + std::to_string(deviceid) +
                        " v@40=" + std::to_string(pre) + " (pre-neutralize)");
            }
            return;
        }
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
            // F-005 round 19f: capture the PRE-freeze position for the
            // overlay's virtual cursor. Under XWayland pointer-lock the
            // server cursor is pinned (XQueryPointer is static) but these
            // synthetic core motion events carry moving coordinates - they
            // are the only live position source while blocking.
            g_overlayCursorX.store(event_return->xmotion.x_root, std::memory_order_relaxed);
            g_overlayCursorY.store(event_return->xmotion.y_root, std::memory_order_relaxed);
            g_overlayCursorValid.store(true, std::memory_order_relaxed);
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
        } while (inputBlockedNow() && event_return->type == MotionNotify);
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

        if (!g_isOverlayPolling && inputBlockedNow())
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

        if (!inputBlockedNow())
            return result;

        // Zero button state — no accidental clicks reach the game
        if (mask_return)
            *mask_return &= ~(Button1Mask | Button2Mask | Button3Mask | Button4Mask | Button5Mask);

        // Freeze cursor position — prevents camera drift
        if (root_x_return) *root_x_return = g_frozenRootX;
        if (root_y_return) *root_y_return = g_frozenRootY;
        if (win_x_return)  *win_x_return  = g_frozenWinX;
        if (win_y_return)  *win_y_return  = g_frozenWinY;

        // F-005 round 16: prove the freeze engages from wine's threads - the
        // returned coordinates must always equal the frozen snapshot.
        if (root_x_return)
        {
            static std::atomic<uint64_t> s_qp{0};
            uint64_t n = ++s_qp;
            if (n == 1 || n % 500 == 0)
                vkBasalt::Logger::debug(
                    "evt querypointer x_root=" + std::to_string(*root_x_return) +
                    " y_root=" + std::to_string(*root_y_return) +
                    " frozen=(" + std::to_string(g_frozenRootX) + "," +
                    std::to_string(g_frozenRootY) + ")");
        }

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

        // F-005 round 19: publish the blocking state for the OTHER layer
        // instances (explorer.exe's desktop thread pumps root-window/raw events
        // in its own process and must block too). Only the overlay's own
        // instance publishes - every other instance has isOverlayActive()==false
        // and would clobber the shared file. The keymap poll runs every frame in
        // the overlay loop, which doubles as the liveness heartbeat for readers.
        {
            static bool s_lastPublished = false;
            static uint64_t s_pubCount = 0;
            bool localBlocked = vkBasalt::isInputBlocked();
            bool overlayVisible = vkBasalt::isOverlayActive();

            if (overlayVisible)
            {
                s_pubCount++;
                if (localBlocked != s_lastPublished || (s_pubCount % 32) == 0)
                {
                    vkBasalt::publishBlockingState(localBlocked, g_frozenRootX, g_frozenRootY);
                    s_lastPublished = localBlocked;
                }
            }
            else if (s_lastPublished)
            {
                // overlay closed in this instance: clear the shared state once
                vkBasalt::publishBlockingState(false, 0, 0);
                s_lastPublished = false;
            }
        }

        // Block all keyboard state when overlay is active and wants input
        // BYPASS: Allow if g_isOverlayPolling is true
        if (!g_isOverlayPolling && inputBlockedNow())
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

        // F-005 round 19e: GE evtype census across ALL layer instances - the
        // mixed log made per-process attribution impossible so far.
        {
            static std::atomic<uint64_t> s_geAll{0};
            static std::atomic<uint64_t> s_ge13{0}, s_ge17{0}, s_geOther{0};
            uint64_t total = ++s_geAll;
            if (cookie->evtype == XI_RawMotion) ++s_ge13;
            else if (cookie->evtype == XI_RawKeyPress || cookie->evtype == XI_RawKeyRelease) ++s_ge17;
            else ++s_geOther;
            if (total % 500 == 0)
                vkBasalt::Logger::debug(
                    "geteventdata census total=" + std::to_string(total) +
                    " ev13=" + std::to_string(s_ge13.load()) +
                    " ev17=" + std::to_string(s_ge17.load()) +
                    " other=" + std::to_string(s_geOther.load()) +
                    " pid=" + std::to_string((unsigned long) getpid()));
        }

        if (!result || !cookie)
            return result;

        // Allow the overlay's own polling to pass through unmodified
        if (g_isOverlayPolling)
            return result;

        if (!inputBlockedNow())
            return result;

        // XI2 raw events: cookie->data is an XIRawEvent allocated by libX11's
        // copy routine. Field offsets are VERIFIED against the system header
        // XInput2.h (F-005 round 14): detail @56, XIValuatorState @64
        // (mask_len @64, mask pointer @72), raw_values pointer @88. The
        // previous hand-written structs shifted every field by 8 bytes (they
        // omitted `time` and shrank `serial`), so the old neutralization wrote
        // into time/padding - inert at best, out-of-bounds at worst.
        // Zero PRESSES only: releases pass through so the game's raw-input
        // state clears when keys are let go while the overlay is open.
        auto* raw = static_cast<unsigned char*>(cookie->data);
        if (!raw)
            return result;

        // F-005 round 16: per-type counters for the payload fetches (sampled
        // tracing missed the raw-motion question twice), and RAW MOTION events
        // are logged EVERY time with pre/post values so the session proves
        // both delivery and neutralization unambiguously.
        {
            static std::atomic<uint64_t> s_ge{0}, s_geRawMotion{0}, s_geRawKey{0}, s_geOther{0};
            uint64_t n = ++s_ge;
            const char* bucket = "other";
            if (cookie->evtype == XI_RawMotion)      { ++s_geRawMotion; bucket = "rawmotion"; }
            else if (cookie->evtype == XI_RawKeyPress || cookie->evtype == XI_RawKeyRelease)
                                                     { ++s_geRawKey; bucket = "rawkey"; }
            else                                     { ++s_geOther; }
            if (n % 500 == 0)
                vkBasalt::Logger::debug(
                    "evt geteventdata calls=" + std::to_string(n) +
                    " rawmotion=" + std::to_string(s_geRawMotion.load()) +
                    " rawkey=" + std::to_string(s_geRawKey.load()) +
                    " other=" + std::to_string(s_geOther.load()));
            (void) bucket;
        }

        if (cookie->evtype == XI_RawKeyPress || cookie->evtype == XI_RawButtonPress)
        {
            constexpr ptrdiff_t kDetailOffset = 56; // offsetof(XIRawEvent, detail)
            int zero = 0;
            std::memcpy(raw + kDetailOffset, &zero, sizeof(zero));
        }
        else if (cookie->evtype == XI_RawMotion)
        {
            // Raw motion: zero BOTH value arrays so relative-delta cameras
            // (wine Raw Input) see no motion. The axis count comes from the
            // valuator mask bits; libX11's copy routine allocates both arrays
            // sized to the mask. Wine 11's X11DRV_RawMotion reads
            // event->valuators.values (@80 pointer); raw_values (@88) is a
            // second copy of the same data (round 14 zeroed only raw_values
            // and the camera kept rotating; round 15 closes the actual path).
            constexpr ptrdiff_t kMaskLenOffset   = 64; // XIValuatorState.mask_len
            constexpr ptrdiff_t kMaskPtrOffset   = 72; // XIValuatorState.mask
            constexpr ptrdiff_t kValuesOffset    = 80; // XIValuatorState.values
            constexpr ptrdiff_t kRawValuesOffset = 88; // XIRawEvent.raw_values
            int maskLen = 0;
            unsigned char* mask = nullptr;
            double* values = nullptr;
            double* rawValues = nullptr;
            std::memcpy(&maskLen, raw + kMaskLenOffset, sizeof(maskLen));
            std::memcpy(&mask, raw + kMaskPtrOffset, sizeof(mask));
            std::memcpy(&values, raw + kValuesOffset, sizeof(values));
            std::memcpy(&rawValues, raw + kRawValuesOffset, sizeof(rawValues));
            if (mask && maskLen > 0 && maskLen <= 64)
            {
                // F-005 round 19d: BEFORE zeroing, capture the real pointer
                // position. This instance (whichever process receives the raw
                // motion - in practice the desktop thread in explorer.exe) is
                // the only place the true position exists while blocking; the
                // overlay reads it from the shared cursor file.
                int axis = 0;
                for (int b = 0; b < maskLen; b++)
                    for (unsigned char m = mask[b]; m; m >>= 1, axis++)
                    {
                        if (m & 1)
                        {
                            if (values) values[axis] = 0.0;
                            if (rawValues) rawValues[axis] = 0.0;
                        }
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
        if (!g_isOverlayPolling && inputBlockedNow())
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
    // dlsym interposition (F-005 round 15).
    //
    // Wine resolves the raw-event data accessor through a SCOPED symbol lookup:
    //   x11drv_main.c: pXGetEventData = dlsym( libx11, "XGetEventData" );
    // A scoped dlsym searches only libX11 and its dependencies, so the exported
    // XGetEventData interposition never saw the raw-event fetch - wine read the
    // real pointer deltas from the cookie data while every event-level hook
    // reported a complete block (the camera leak, rounds 11-14). Returning our
    // hooks for that name pair closes the bypass; everything else passes
    // through untouched. RTLD_NEXT lookups (our own hook initialization) must
    // keep resolving the real functions.
    typedef void* (*dlsym_ptr)(void*, const char*);
    static dlsym_ptr real_dlsym = nullptr;

    XHOOK_EXPORT void* dlsym(void* handle, const char* symbol)
    {
        if (!real_dlsym)
        {
            // dlvsym is not exported by this library, so this call cannot
            // recurse into the hook. glibc keeps dlsym under the libdl compat
            // version; 2.34 moved it into libc under a new one.
            real_dlsym = (dlsym_ptr) dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.2.5");
            if (!real_dlsym)
                real_dlsym = (dlsym_ptr) dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.34");
        }

        if (handle != RTLD_NEXT) // symbol is nonnull per the dlsym contract
        {
            if (!std::strcmp(symbol, "XGetEventData"))
            {
                static std::atomic<uint64_t> s_dlsymGot{0};
                uint64_t n = ++s_dlsymGot;
                if (n == 1 || n % 100 == 0)
                    vkBasalt::Logger::debug("dlsym interposed: XGetEventData (lookups=" +
                                            std::to_string(n) + ")");
                return (void*) XGetEventData;
            }
            if (!std::strcmp(symbol, "XFreeEventData"))
                return (void*) XFreeEventData;
        }

        return real_dlsym(handle, symbol);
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
        } while (inputBlockedNow() && event_return->type == MotionNotify);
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
        } while (result && inputBlockedNow() && event_return->type == MotionNotify);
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
        } while (inputBlockedNow() && event_return->type == MotionNotify);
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
        } while (result && inputBlockedNow() && event_return->type == MotionNotify);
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
        } while (inputBlockedNow() && event_return->type == MotionNotify);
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
        } while (result && inputBlockedNow() && event_return->type == MotionNotify);
        return result;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////
    // XCB-level event interposition (F-005 round 14).
    //
    // Round-13 ground truth: Xlib-level blocking is COMPLETE (29/29 core motion
    // events frozen; presses kc=255; releases pass) yet the camera still rotates.
    // The deltas flow below the Xlib fetch family: wine 11 can read the shared
    // xcb connection directly (xcb_wait_for_event/xcb_poll_for_event/...),
    // bypassing every Xlib hook. These hooks neutralize input payloads inside
    // the xcb buffers themselves; the HOOK_TRACE counters also prove whether
    // wine actually uses this path at all.
    //
    // Wire offsets verified against the system headers (F-005 round 14):
    //   xcb_generic_event_t = 36 bytes (full_sequence @32). Core events:
    //   keycode/button detail @1, root_x/y @20/22, event_x/y @24/26, state @28.
    //   XI2 GenericEvent: evtype @8, detail @16, valuators_len @22, flags @24,
    //   mask @36, raw values after the mask; total wire size = 32 + length*4.
    //   xcb_query_pointer reply: root_x/y @16/18, win_x/y @20/22, mask @24.
    // Blocking semantics mirror the Xlib path: presses neutralized, releases
    // pass (key-stuck fix), motion frozen to the overlay-open snapshot.

    typedef xcb_generic_event_t* (*xcb_wait_for_event_ptr)(xcb_connection_t*);
    typedef xcb_generic_event_t* (*xcb_poll_for_event_ptr)(xcb_connection_t*);
    typedef xcb_generic_event_t* (*xcb_wait_for_special_event_ptr)(xcb_connection_t*, xcb_special_event_t*);
    typedef xcb_generic_event_t* (*xcb_poll_for_special_event_ptr)(xcb_connection_t*, xcb_special_event_t*);
    typedef int   (*xcb_poll_for_reply_ptr)(xcb_connection_t*, unsigned int, void**, xcb_generic_error_t**);
    typedef void* (*xcb_wait_for_reply_ptr)(xcb_connection_t*, unsigned int, xcb_generic_error_t**);

    static xcb_wait_for_event_ptr         real_xcb_wait_for_event         = nullptr;
    static xcb_poll_for_event_ptr         real_xcb_poll_for_event         = nullptr;
    static xcb_wait_for_special_event_ptr real_xcb_wait_for_special_event = nullptr;
    static xcb_poll_for_special_event_ptr real_xcb_poll_for_special_event = nullptr;
    static xcb_poll_for_reply_ptr         real_xcb_poll_for_reply         = nullptr;
    static xcb_wait_for_reply_ptr         real_xcb_wait_for_reply         = nullptr;

    // Event-type constants come from xcb.h/xproto.h macros (XCB_GE_GENERIC 35,
    // XCB_KEY_PRESS 2, XCB_BUTTON_PRESS 4, XCB_MOTION_NOTIFY 6, ...). Replies
    // carry the request opcode as their response_type, so a QueryPointer
    // reply is identified by XCB_QUERY_POINTER (38).

    // Zero the raw valuator values (and detail/flags) of an XI2 raw event in a
    // wire-format buffer. `cap` bounds the writable region (sizeof(XEvent)=192
    // for the XEvent shell; the exact wire size for xcb buffers). Mask bits are
    // kept: "axis moved, by 0" is exactly the no-delta payload we want.
    static void neutralizeXcbRawBody(unsigned char* buf, size_t cap)
    {
        uint16_t evtype = (uint16_t) buf[8] | ((uint16_t) buf[9] << 8);
        if (evtype != XI_RawMotion && evtype != XI_RawButtonPress &&
            evtype != XI_RawButtonRelease && evtype != XI_RawKeyPress &&
            evtype != XI_RawKeyRelease)
            return;

        std::memset(buf + 16, 0, 4); // detail
        std::memset(buf + 24, 0, 4); // flags

        uint32_t length = 0;
        std::memcpy(&length, buf + 4, sizeof(length));
        uint16_t valuatorsLen = (uint16_t) buf[22] | ((uint16_t) buf[23] << 8);
        size_t valuesStart = 36 + (size_t) valuatorsLen * 4;
        size_t wireEnd = 32 + (size_t) length * 4;
        size_t end = wireEnd < cap ? wireEnd : cap;
        if (valuesStart < end)
            std::memset(buf + valuesStart, 0, end - valuesStart);
    }

    // Post-process one xcb event with the shared blocking semantics.
    static void postProcessXcbEvent(xcb_generic_event_t* event, const char* via)
    {
        if (!event || g_isOverlayPolling || !inputBlockedNow())
            return;

        auto* buf = reinterpret_cast<unsigned char*>(event);
        if (buf[0] == XCB_GE_GENERIC)
        {
            neutralizeXcbRawBody(buf, SIZE_MAX);
            static std::atomic<uint64_t> s_geSeen{0};
            uint64_t n = ++s_geSeen;
            if (n == 1 || n % 200 == 0)
            {
                uint16_t evtype = (uint16_t) buf[8] | ((uint16_t) buf[9] << 8);
                uint32_t detail = 0;
                std::memcpy(&detail, buf + 16, sizeof(detail));
                vkBasalt::Logger::debug(
                    "xcb evt GE evtype=" + std::to_string(evtype) +
                    " detail=" + std::to_string(detail) +
                    " via=" + via);
            }
            return;
        }

        switch (buf[0])
        {
        case XCB_KEY_PRESS:
            buf[1] = 255; // keycode 255 = unmapped (0 proved unsafe, F-005 round 8)
            std::memset(buf + 28, 0, 2); // state
            return;
        case XCB_BUTTON_PRESS:
            buf[1] = 0; // button 0 = not a real button
            std::memset(buf + 28, 0, 2);
            return;
        case XCB_MOTION_NOTIFY:
        {
            // Freeze to the overlay-open snapshot: constant coordinates make
            // every relative delta zero. (If wine never fetches through Xlib,
            // the snapshot stays (0,0) - still constant, still no rotation.)
            int16_t rx = (int16_t) g_frozenRootX, ry = (int16_t) g_frozenRootY;
            int16_t wx = (int16_t) g_frozenWinX,  wy = (int16_t) g_frozenWinY;
            std::memcpy(buf + 20, &rx, 2); // root_x
            std::memcpy(buf + 22, &ry, 2); // root_y
            std::memcpy(buf + 24, &wx, 2); // event_x
            std::memcpy(buf + 26, &wy, 2); // event_y
            std::memset(buf + 28, 0, 2);   // state
            return;
        }
        default:
            return; // releases pass (key-stuck fix, round 11)
        }
    }

    // Freeze the pointer position in a xcb_query_pointer REPLY while blocking.
    static void postProcessXcbReply(void* reply, const char* via)
    {
        if (!reply || g_isOverlayPolling || !inputBlockedNow())
            return;

        unsigned char* r = (unsigned char*) reply;
        if (r[0] != XCB_QUERY_POINTER) // reply response_type = request opcode
            return;

        int16_t rx = (int16_t) g_frozenRootX, ry = (int16_t) g_frozenRootY;
        int16_t wx = (int16_t) g_frozenWinX,  wy = (int16_t) g_frozenWinY;
        std::memcpy(r + 16, &rx, 2); // root_x
        std::memcpy(r + 18, &ry, 2); // root_y
        std::memcpy(r + 20, &wx, 2); // win_x
        std::memcpy(r + 22, &wy, 2); // win_y
        std::memset(r + 24, 0, 2);   // button/modifier mask
    }

    XHOOK_EXPORT xcb_generic_event_t* xcb_wait_for_event(xcb_connection_t* connection)
    {
        if (!real_xcb_wait_for_event)
            real_xcb_wait_for_event = (xcb_wait_for_event_ptr) dlsym(RTLD_NEXT, "xcb_wait_for_event");
        if (!real_xcb_wait_for_event)
            { return nullptr; } // dlsym transiently NULL inside the loader's ICD dlopen window (F-006)
        HOOK_TRACE("xcb_wait_for_event");
        xcb_generic_event_t* event = real_xcb_wait_for_event(connection);
        postProcessXcbEvent(event, "xcb_wait_for_event");
        return event;
    }

    XHOOK_EXPORT xcb_generic_event_t* xcb_poll_for_event(xcb_connection_t* connection)
    {
        if (!real_xcb_poll_for_event)
            real_xcb_poll_for_event = (xcb_poll_for_event_ptr) dlsym(RTLD_NEXT, "xcb_poll_for_event");
        if (!real_xcb_poll_for_event)
            { return nullptr; } // dlsym transiently NULL inside the loader's ICD dlopen window (F-006)
        HOOK_TRACE("xcb_poll_for_event");
        xcb_generic_event_t* event = real_xcb_poll_for_event(connection);
        postProcessXcbEvent(event, "xcb_poll_for_event");
        return event;
    }

    XHOOK_EXPORT xcb_generic_event_t* xcb_wait_for_special_event(xcb_connection_t* connection,
                                                                 xcb_special_event_t* special_event)
    {
        if (!real_xcb_wait_for_special_event)
            real_xcb_wait_for_special_event =
                (xcb_wait_for_special_event_ptr) dlsym(RTLD_NEXT, "xcb_wait_for_special_event");
        if (!real_xcb_wait_for_special_event)
            { return nullptr; } // dlsym transiently NULL inside the loader's ICD dlopen window (F-006)
        HOOK_TRACE("xcb_wait_for_special_event");
        xcb_generic_event_t* event = real_xcb_wait_for_special_event(connection, special_event);
        postProcessXcbEvent(event, "xcb_wait_for_special_event");
        return event;
    }

    XHOOK_EXPORT xcb_generic_event_t* xcb_poll_for_special_event(xcb_connection_t* connection,
                                                                 xcb_special_event_t* special_event)
    {
        if (!real_xcb_poll_for_special_event)
            real_xcb_poll_for_special_event =
                (xcb_poll_for_special_event_ptr) dlsym(RTLD_NEXT, "xcb_poll_for_special_event");
        if (!real_xcb_poll_for_special_event)
            { return nullptr; } // dlsym transiently NULL inside the loader's ICD dlopen window (F-006)
        HOOK_TRACE("xcb_poll_for_special_event");
        xcb_generic_event_t* event = real_xcb_poll_for_special_event(connection, special_event);
        postProcessXcbEvent(event, "xcb_poll_for_special_event");
        return event;
    }

    XHOOK_EXPORT int xcb_poll_for_reply(xcb_connection_t* connection, unsigned int request,
                                        void** reply, xcb_generic_error_t** error)
    {
        if (!real_xcb_poll_for_reply)
            real_xcb_poll_for_reply = (xcb_poll_for_reply_ptr) dlsym(RTLD_NEXT, "xcb_poll_for_reply");
        if (!real_xcb_poll_for_reply)
            { return 0; } // dlsym transiently NULL inside the loader's ICD dlopen window (F-006)
        HOOK_TRACE("xcb_poll_for_reply");
        int result = real_xcb_poll_for_reply(connection, request, reply, error);
        if (result == 1)
            postProcessXcbReply(reply ? *reply : nullptr, "xcb_poll_for_reply");
        return result;
    }

    XHOOK_EXPORT void* xcb_wait_for_reply(xcb_connection_t* connection, unsigned int request,
                                          xcb_generic_error_t** error)
    {
        if (!real_xcb_wait_for_reply)
            real_xcb_wait_for_reply = (xcb_wait_for_reply_ptr) dlsym(RTLD_NEXT, "xcb_wait_for_reply");
        HOOK_TRACE("xcb_wait_for_reply");
        if (!real_xcb_wait_for_reply)
        {
            // dlsym(RTLD_NEXT) can transiently fail when the first call lands
            // inside the Vulkan loader's ICD dlopen window (F-006): the reply
            // is an error return, which xcb callers handle.
            return nullptr;
        }
        void* reply = real_xcb_wait_for_reply(connection, request, error);
        postProcessXcbReply(reply, "xcb_wait_for_reply");
        return reply;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////
    // open/openat diagnostics (F-005 round 17).
    //
    // Round 16 proved wine's X11 side generates ZERO mouse input while the
    // game receives WM_MOUSEMOVE/WM_INPUT with real moving coordinates, so the
    // camera deltas enter outside the X11 event stream. A direct evdev/hidraw
    // reader inside the game process (anti-cheat, injected DLL) would open
    // /dev/input/event* or /dev/hidraw*; this hook makes those opens visible
    // in the layer log. Pure diagnostics: the call passes through untouched.
    static bool isInputDevicePath(const char* path)
    {
        return path && (std::strncmp(path, "/dev/input", 10) == 0 ||
                        std::strncmp(path, "/dev/hidraw", 11) == 0);
    }

    static void logInputDeviceOpen(const char* path, int fd)
    {
        static std::atomic<uint64_t> s_open{0};
        uint64_t n = ++s_open;
        if (n == 1 || n % 100 == 0)
            vkBasalt::Logger::debug(
                "open input-device path=" + std::string(path) +
                " fd=" + std::to_string(fd) +
                " opens=" + std::to_string(n) +
                " tid=" + std::to_string((unsigned long) syscall(SYS_gettid)));
    }

    typedef int (*openat_ptr)(int, const char*, int, ...);
    typedef int (*open_ptr)(const char*, int, ...);

    static open_ptr real_open64 = nullptr;
    static openat_ptr real_openat64 = nullptr;

    // glibc's headers carry `open`/`openat` under an __asm__ rename to the
    // 64-bit names (any literal definition in this TU would emit open64/
    // openat64 and collide), and wine builds with _FILE_OFFSET_BITS=64, so the
    // 64-bit symbols are the ones every wine-side caller binds to.
    XHOOK_EXPORT int openat64(int dirfd, const char* pathname, int flags, ...)
    {
        if (!real_openat64)
            real_openat64 = (openat_ptr) dlsym(RTLD_NEXT, "openat64");

        mode_t mode = 0;
        if (flags & (O_CREAT | O_TMPFILE))
        {
            va_list args;
            va_start(args, flags);
            mode = (mode_t) va_arg(args, int);
            va_end(args);
        }

        int fd = real_openat64(dirfd, pathname, flags, mode);
        if (isInputDevicePath(pathname))
            logInputDeviceOpen(pathname, fd);
        return fd;
    }

    XHOOK_EXPORT int open64(const char* pathname, int flags, ...)
    {
        if (!real_open64)
            real_open64 = (open_ptr) dlsym(RTLD_NEXT, "open64");

        mode_t mode = 0;
        if (flags & (O_CREAT | O_TMPFILE))
        {
            va_list args;
            va_start(args, flags);
            mode = (mode_t) va_arg(args, int);
            va_end(args);
        }

        int fd = real_open64(pathname, flags, mode);
        if (isInputDevicePath(pathname))
            logInputDeviceOpen(pathname, fd);
        return fd;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////
    // C boundary API consumed by the layer through weak symbols (F-006). Defined
    // here because the blocking state and the polling-bypass flag live in this
    // library; the layer stays functional without it (Launch-12 mode).
    XHOOK_EXPORT void vkbasalt_hooks_set_overlay_active(int active)
    {
        vkBasalt::s_overlayActive.store(active != 0, std::memory_order_relaxed);
    }

    XHOOK_EXPORT void vkbasalt_hooks_init_input_blocker(int enabled)
    {
        vkBasalt::initInputBlocker(enabled != 0);
    }

    XHOOK_EXPORT void vkbasalt_hooks_set_input_blocked(int blocked)
    {
        vkBasalt::setInputBlocked(blocked != 0);
    }

    XHOOK_EXPORT int vkbasalt_hooks_is_input_blocked(void)
    {
        return vkBasalt::isInputBlocked() ? 1 : 0;
    }

    XHOOK_EXPORT void vkbasalt_hooks_begin_overlay_polling(void)
    {
        g_isOverlayPolling = true;
    }

    XHOOK_EXPORT void vkbasalt_hooks_end_overlay_polling(void)
    {
        g_isOverlayPolling = false;
    }

} // namespace vkBasalt

namespace vkBasalt
{
    // F-006: resolve every real_* pointer eagerly at preload time. The lazy
    // per-call dlsym(RTLD_NEXT) can transiently return NULL when the first
    // hooked call lands inside the Vulkan loader's ICD dlopen window (observed
    // as a NULL-call SIGSEGV from XOpenDisplay in vkEnumerateInstanceExtension
    // Properties), so all pointers are cached before main() and the per-call
    // retry stays only as a fallback.
    void resolveHookedSymbols()
    {
#define VKB_RESOLVE(var, name) \
    if (!var) \
        var = reinterpret_cast<decltype(var)>(dlsym(RTLD_NEXT, name));
        VKB_RESOLVE(real_XNextEvent, "XNextEvent")
        VKB_RESOLVE(real_XPeekEvent, "XPeekEvent")
        VKB_RESOLVE(real_XQueryPointer, "XQueryPointer")
        VKB_RESOLVE(real_XQueryKeymap, "XQueryKeymap")
        VKB_RESOLVE(real_XGrabPointer, "XGrabPointer")
        VKB_RESOLVE(real_XGrabKeyboard, "XGrabKeyboard")
        VKB_RESOLVE(real_XGetEventData, "XGetEventData")
        VKB_RESOLVE(real_XFreeEventData, "XFreeEventData")
        VKB_RESOLVE(real_xcb_wait_for_event, "xcb_wait_for_event")
        VKB_RESOLVE(real_xcb_poll_for_event, "xcb_poll_for_event")
        VKB_RESOLVE(real_xcb_wait_for_special_event, "xcb_wait_for_special_event")
        VKB_RESOLVE(real_xcb_poll_for_special_event, "xcb_poll_for_special_event")
        VKB_RESOLVE(real_xcb_poll_for_reply, "xcb_poll_for_reply")
        VKB_RESOLVE(real_xcb_wait_for_reply, "xcb_wait_for_reply")
        VKB_RESOLVE(real_XWarpPointer, "XWarpPointer")
        VKB_RESOLVE(real_XIfEvent, "XIfEvent")
        VKB_RESOLVE(real_XCheckIfEvent, "XCheckIfEvent")
        VKB_RESOLVE(real_XWindowEvent, "XWindowEvent")
        VKB_RESOLVE(real_XCheckWindowEvent, "XCheckWindowEvent")
        VKB_RESOLVE(real_XMaskEvent, "XMaskEvent")
        VKB_RESOLVE(real_XCheckMaskEvent, "XCheckMaskEvent")
#undef VKB_RESOLVE
    }
} // namespace vkBasalt

extern "C" __attribute__((constructor)) void vkbasalt_hooks_ctor()
{
    vkBasalt::resolveHookedSymbols();
}

namespace vkBasalt
{
    // F-005 round 19f: the overlay reads the virtual cursor position captured
    // from the pre-freeze core motion coordinates (see x11_hook.cpp).
    bool overlayVirtualCursor(int* x, int* y)
    {
        if (!g_overlayCursorValid.load(std::memory_order_relaxed))
            return false;
        if (x) *x = (int) g_overlayCursorX.load(std::memory_order_relaxed);
        if (y) *y = (int) g_overlayCursorY.load(std::memory_order_relaxed);
        return true;
    }
}