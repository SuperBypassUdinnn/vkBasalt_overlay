#include "mouse_input.hpp"
#include "logger.hpp"
#include "input_hook_control.hpp"

#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>
#include <cstdlib>
#include <cstring>

// Forward declaration - avoid circular dependency
namespace vkBasalt {
    bool isInputGrabbedX11();
}

namespace vkBasalt
{
    static Display* display = nullptr;
    static int xiOpcode = 0;
    static float scrollAccumulator = 0.0f;

    MouseState getMouseState()
    {
        MouseState state;

        // Initialize X11 and XInput2 once
        if (!display)
        {
            const char* disVar = getenv("DISPLAY");
            if (!disVar || !*disVar)
            {
                // Check if we're on Wayland
                const char* waylandDisplay = getenv("WAYLAND_DISPLAY");
                const char* sessionType = getenv("XDG_SESSION_TYPE");
                
                static bool warningShown = false;
                if (!warningShown && ((waylandDisplay && *waylandDisplay) || 
                    (sessionType && !strcmp(sessionType, "wayland"))))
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

        // Process scroll events and pointer events when grab is active
        while (XPending(display) > 0)
        {
            XEvent ev;
            XNextEvent(display, &ev);
            
            // Handle pointer events when grab is active (GrabModeSync)
            if (ev.type == ButtonPress || ev.type == ButtonRelease || ev.type == MotionNotify)
            {
                // Discard pointer events when grab is active (prevents events from reaching the game)
                // AsyncPointer allows overlay to process events without replaying to game
                if (vkBasalt::isInputGrabbedX11())
                {
                    XAllowEvents(display, AsyncPointer, CurrentTime);
                }
            }
            
            if (ev.xcookie.type == GenericEvent && ev.xcookie.extension == xiOpcode &&
                XGetEventData(display, &ev.xcookie))
            {
                if (ev.xcookie.evtype == XI_RawButtonPress)
                {
                    int button = ((XIRawEvent*)ev.xcookie.data)->detail;
                    if (button == 4) scrollAccumulator += 1.0f;
                    else if (button == 5) scrollAccumulator -= 1.0f;
                }
                XFreeEventData(display, &ev.xcookie);
            }
        }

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
