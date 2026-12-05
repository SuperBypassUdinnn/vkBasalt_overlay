#include "mouse_input.hpp"
#include "logger.hpp"
#include "input_hook_control.hpp"
#include "input_blocker.hpp"
#include "session_detector.hpp"

#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>
#include <cstdlib>
#include <cstring>

namespace vkBasalt
{
    static Display* display = nullptr;
    static int xiOpcode = 0;
    static float scrollAccumulator = 0.0f;

    // F-005 round 19b: virtual cursor driven by XI2 raw motion deltas.
    // While the game's pointer lock pins the X server cursor (XQueryPointer
    // returns a static position), the raw motion events still carry the real
    // pointer movement; the overlay accumulates them here so its cursor keeps
    // following the mouse while blocking.
    static bool vcursorValid = false;         // has a blocked-mode position
    static bool lastRawValid = false;         // have a previous raw position
    static double lastRawX = 0.0, lastRawY = 0.0;
    static bool virtualRootValid = false;     // virtual cursor tracked in root coords
    static double virtualRootX = 0.0, virtualRootY = 0.0;

    MouseState getMouseState()
    {
        MouseState state;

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
                    // XI_RawMotion (13) + XI_RawButtonPress (15): raw motion drives
                    // the overlay's virtual cursor while the game's pointer lock
                    // pins the server cursor (F-005 round 19b).
                    unsigned char mask[3] = {0}; // covers event-type bits 0..23
                    XISetMask(mask, XI_RawButtonPress);
                    XISetMask(mask, XI_RawMotion);

                    XIEventMask eventMask = {XIAllMasterDevices, sizeof(mask), mask};
                    XISelectEvents(display, DefaultRootWindow(display), &eventMask, 1);
                    Logger::debug("Mouse input initialized successfully (X11/XWayland)");
                }
            }
        }

        // Process scroll + raw motion events via XI2.
        // Bypass our own hooks: these events feed the overlay, and an active
        // blocking state would otherwise zero them (see F-005 defect D2).
        beginOverlayPolling();
        while (XPending(display) > 0)
        {
            XEvent ev;
            XNextEvent(display, &ev);

            if (ev.xcookie.type == GenericEvent && ev.xcookie.extension == xiOpcode &&
                XGetEventData(display, &ev.xcookie))
            {
                if (ev.xcookie.evtype == XI_RawButtonPress)
                {
                    int button = ((XIRawEvent*)ev.xcookie.data)->detail;
                    if (button == 4) scrollAccumulator += 1.0f;
                    else if (button == 5) scrollAccumulator -= 1.0f;
                }
                else if (ev.xcookie.evtype == XI_RawMotion)
                {
                    // Raw valuators are absolute axis positions; the delta to
                    // the previous event is the real pointer movement. Iterate
                    // the mask bits - the values array only covers set bits.
                    XIRawEvent* raw = (XIRawEvent*)ev.xcookie.data;
                    if (raw && raw->valuators.values)
                    {
                        double nx = lastRawX, ny = lastRawY;
                        int axis = 0;
                        const double* vals = raw->valuators.values;
                        for (int b = 0; b < raw->valuators.mask_len; b++)
                        {
                            for (unsigned char m = raw->valuators.mask[b]; m; m >>= 1, axis++)
                            {
                                if (m & 1)
                                {
                                    if (axis == 0) nx = *vals;
                                    else if (axis == 1) ny = *vals;
                                    vals++;
                                }
                            }
                        }

                        if (lastRawValid && virtualRootValid)
                        {
                            virtualRootX += nx - lastRawX;
                            virtualRootY += ny - lastRawY;
                        }
                        lastRawX = nx;
                        lastRawY = ny;
                        lastRawValid = true;
                        virtualRootValid = true;
                    }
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

        // F-005 round 19b: while blocking, the game's pointer lock pins the
        // X server cursor (XQueryPointer returns a static position), so the
        // overlay cursor is driven by the accumulated raw-motion deltas
        // instead, clamped to the focused window.
        if (vkBasalt::isInputBlocked() && queryResult && virtualRootValid)
        {
            if (!vcursorValid)
            {
                // seed the virtual cursor at the pinned position
                virtualRootX = rootX;
                virtualRootY = rootY;
                vcursorValid = true;
            }

            int ox = 0, oy = 0;
            Window childAt = None;
            XTranslateCoordinates(display, focused, root, 0, 0, &ox, &oy, &childAt);

            unsigned int ww = 0, wh = 0, bw = 0, depth = 0;
            Window geomRoot = None;
            int gx = 0, gy = 0;
            if (XGetGeometry(display, focused, &geomRoot, &gx, &gy, &ww, &wh, &bw, &depth))
            {
                double minX = gx, minY = gy;
                double maxX = gx + (double) ww - 1;
                double maxY = gy + (double) wh - 1;
                if (virtualRootX < minX) virtualRootX = minX;
                if (virtualRootY < minY) virtualRootY = minY;
                if (virtualRootX > maxX) virtualRootX = maxX;
                if (virtualRootY > maxY) virtualRootY = maxY;
            }

            state.x = (int) (virtualRootX - ox);
            state.y = (int) (virtualRootY - oy);
        }
        else
        {
            // unblocked: resync the virtual cursor to the real position
            virtualRootX = rootX;
            virtualRootY = rootY;
            virtualRootValid = queryResult;
            vcursorValid = false;
        }

        state.scrollDelta = scrollAccumulator;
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
