// Purpose: X11 mouse input backend for the overlay - pointer position, button
//          state, and scroll accumulation feeding the ImGui overlay.
// Data & Logic Flow: getMouseState runs on the overlay frame path: the XI2
//          raw-button queue is drained for scroll (wrapped in the
//          begin/endOverlayPolling bypass so our own blocking hooks leave it
//          alone), the real pointer position and button mask come from
//          XQueryPointer, and while input blocking is active the cursor
//          position and wheel instead come from the kernel evdev capture in
//          evdev_cursor.cpp (the X server sprite is pinned under pointer
//          lock, F-005 round 19g). hideGameCursor/showGameCursor toggle the
//          XFixes cursor sprite.
// Key Components: getMouseState, hideGameCursor, showGameCursor, the
//          display/xiOpcode statics, and scrollAccumulator.
#include "mouse_input.hpp"
#include "logger.hpp"
#include "input_hook_control.hpp"
#include "session_detector.hpp"
#include "evdev_cursor.hpp"

#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>
#include <cstdlib>
#include <atomic>
#include <cstring>

namespace vkBasalt
{
    static Display* display = nullptr;
    static int xiOpcode = 0;
    static float scrollAccumulator = 0.0f;

    MouseState getMouseState()
    {
        MouseState state;

        // F-007: arm the kernel-evdev capture once (all EV_REL devices).
        initEvdevCursor();

        // Initialize X11 and XInput2 once
        if (!display)
        {
            const char* disVar = getenv("DISPLAY");
            if (!disVar || !*disVar)
            {
                // Check what we know about the session (surface evidence beats env)
                static bool warningShown = false;
                if (!warningShown && isWaylandSession())
                {
                    Logger::warn("vkBasalt overlay: Mouse input requires X11 DISPLAY.");
                    Logger::warn("Running on Wayland without X11 - mouse input will not work.");
                    Logger::warn("Use XWayland by ensuring DISPLAY is set in your environment.");
                    warningShown = true;
                }
                return state;
            }

            display = XOpenDisplay(disVar);
            if (!display)
            {
                Logger::err("Failed to open X11 display for mouse input.");
                return state;
            }

            int event, error;
            if (XQueryExtension(display, "XInputExtension", &xiOpcode, &event, &error))
            {
                int major = 2, minor = 0;
                if (XIQueryVersion(display, &major, &minor) == Success)
                {
                    unsigned char mask[XIMaskLen(XI_RawButtonPress)] = {0};
                    XISetMask(mask, XI_RawButtonPress);

                    XIEventMask eventMask = {XIAllMasterDevices, sizeof(mask), mask};
                    XISelectEvents(display, DefaultRootWindow(display), &eventMask, 1);
                    Logger::debug("Mouse input initialized successfully (X11/XWayland)");
                }
            }
        }

        // Process scroll events via XI2 raw button events.
        // Bypass our own hooks: these events feed the overlay, and an active
        // blocking state would otherwise zero them (see F-005 defect D2).
        // While blocking the wheel comes from the kernel evdev capture instead
        // (F-007) - counting both paths would double-count every notch - but
        // the queue must still be drained so stale raw events do not burst on
        // unblock.
        bool blocked = isInputBlocked();
        beginOverlayPolling();
        while (XPending(display) > 0)
        {
            XEvent ev;
            XNextEvent(display, &ev);
            
            if (ev.xcookie.type == GenericEvent && ev.xcookie.extension == xiOpcode &&
                XGetEventData(display, &ev.xcookie))
            {
                if (!blocked && ev.xcookie.evtype == XI_RawButtonPress)
                {
                    int button = ((XIRawEvent*)ev.xcookie.data)->detail;
                    if (button == 4) scrollAccumulator += 1.0f;
                    else if (button == 5) scrollAccumulator -= 1.0f;
                }
                XFreeEventData(display, &ev.xcookie);
            }
        }
        endOverlayPolling();

        // Get pointer state
        Window focused, root, child;
        int revertTo, rootX, rootY;
        unsigned int mask;

        XGetInputFocus(display, &focused, &revertTo);
        if (focused == None || focused == PointerRoot)
            focused = DefaultRootWindow(display);

        // Tell X11 hook that we are polling for the overlay
        beginOverlayPolling();
        
        bool queryResult = XQueryPointer(display, focused, &root, &child, &rootX, &rootY, &state.x, &state.y, &mask);
        
        endOverlayPolling();

        if (queryResult)
        {
            state.leftButton = mask & Button1Mask;
            state.middleButton = mask & Button2Mask;
            state.rightButton = mask & Button3Mask;
        }

        // F-007: under pointer lock the X server cursor sprite is pinned, so
        // the polled position is static while blocking (F-005 round 19g). The
        // kernel evdev capture integrates the physical deltas instead; the
        // buttons above still come from the live XQueryPointer mask.
        float evdevScroll = 0.0f;
        bool evdevActive = false;
        if (blocked)
        {
            Window rootRet;
            int winX, winY;
            unsigned int winW = 0, winH = 0, border = 0, depth = 0;
            if (focused != None &&
                XGetGeometry(display, focused, &rootRet, &winX, &winY, &winW, &winH, &border, &depth))
            {
                evdevActive = pollEvdevVirtualCursor(true, &state.x, &state.y,
                                                     (int) winW, (int) winH, &evdevScroll);
            }
        }
        else
        {
            // Unblocked: keep the capture's internal cursor on the real
            // position so the next blocking transition seeds from the sprite.
            pollEvdevVirtualCursor(false, &state.x, &state.y, 0, 0, nullptr);
        }

        // F-005 round 19g / F-007: sampled ground truth - the polled (pinned)
        // position and the final overlay cursor (evdev-integrated while
        // blocking). The E2E harness asserts win= movement through these lines.
        if (blocked)
        {
            static std::atomic<uint64_t> s_poll{0};
            uint64_t n = ++s_poll;
            if (n == 1 || n % 120 == 0)
                Logger::debug(
                    "overlaycursor poll=" + std::to_string(n) +
                    " root=(" + std::to_string(rootX) + "," + std::to_string(rootY) +
                    ") win=(" + std::to_string(state.x) + "," + std::to_string(state.y) + ")" +
                    " evdev=" + (evdevActive ? "yes" : "no"));
        }

        state.scrollDelta = scrollAccumulator + evdevScroll;
        scrollAccumulator = 0.0f;
        return state;
    }

    // Static state for cursor control
    static bool cursorHidden = false;

    void hideGameCursor()
    {
        // Initialize display if needed (same logic as getMouseState)
        if (!display)
        {
            const char* disVar = getenv("DISPLAY");
            if (!disVar || !*disVar)
                return;
            display = XOpenDisplay(disVar);
            if (!display)
                return;
        }

        if (!cursorHidden)
        {
            // Hide cursor using XFixes (don't ungrab - that's managed by keyboard_input_x11)
            XFixesHideCursor(display, DefaultRootWindow(display));
            cursorHidden = true;
            XFlush(display);
            Logger::debug("Game cursor hidden");
        }
    }

    void showGameCursor()
    {
        if (!display)
            return;

        if (cursorHidden)
        {
            XFixesShowCursor(display, DefaultRootWindow(display));
            cursorHidden = false;
            XFlush(display);
            Logger::debug("Game cursor restored");
        }
    }

} // namespace vkBasalt
