#include "keyboard_input_x11.hpp"
#include "session_detector.hpp"
#include "input_hook_control.hpp"

#include "logger.hpp"

#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xfixes.h>

#include <memory>
#include <functional>

#include <unistd.h>
#include <cstring>

namespace vkBasalt
{
    static Display* kbDisplay = nullptr;
    static int xiOpcode = 0;
    static bool xiInitialized = false;
    static std::string typedCharsAccumulator;
    static std::string lastKeyNameAccumulator;
    static bool backspacePressed = false;
    static bool deletePressed = false;
    static bool enterPressed = false;
    static bool leftPressed = false;
    static bool rightPressed = false;
    static bool upPressed = false;
    static bool downPressed = false;
    static bool escPressed = false;
    static bool f1Pressed = false;
    static bool f2Pressed = false;
    static bool f3Pressed = false;
    static bool f4Pressed = false;
    static bool homePressed = false;
    static bool endPressed = false;

    // Input grab state
    static bool inputGrabbed = false;  // true = overlay has hidden cursor and is managing input
    static bool cursorHidden = false;
    static int xfixesEventBase = 0;
    static int xfixesErrorBase = 0;
    static bool xfixesAvailable = false;

    // Helper to check if input is grabbed (for use in other functions)
    static bool isInputGrabbedX11_internal()
    {
        return inputGrabbed;
    }

    static void initKeyboardX11()
    {
        if (kbDisplay)
            return;

        const char* disVar = getenv("DISPLAY");
        if (!disVar || !*disVar)
        {
            // Check what we know about the session (surface evidence beats env)
            if (isWaylandSession())
            {
                Logger::warn("vkBasalt overlay detected Wayland session without X11 DISPLAY.");
                Logger::warn("Keyboard input will not work on pure Wayland.");
                Logger::warn("Workaround: Run your game with XWayland by ensuring DISPLAY is set.");
                Logger::warn("Example: ENABLE_VKBASALT=1 gamemoderun %command%");
            }
            else
            {
                Logger::err("No DISPLAY environment variable found. Cannot initialize keyboard input.");
            }
            return;
        }

        kbDisplay = XOpenDisplay(disVar);
        if (!kbDisplay)
        {
            Logger::err("Failed to open X11 display for keyboard input.");
            return;
        }

        int event, error;
        if (XQueryExtension(kbDisplay, "XInputExtension", &xiOpcode, &event, &error))
        {
            int major = 2, minor = 0;
            if (XIQueryVersion(kbDisplay, &major, &minor) == Success)
            {
                unsigned char mask[XIMaskLen(XI_RawKeyPress)] = {0};
                XISetMask(mask, XI_RawKeyPress);

                XIEventMask eventMask = {XIAllMasterDevices, sizeof(mask), mask};
                XISelectEvents(kbDisplay, DefaultRootWindow(kbDisplay), &eventMask, 1);
                xiInitialized = true;
                Logger::debug("Keyboard input initialized successfully (X11/XWayland)");
            }
        }
    }

    uint32_t convertToKeySymX11(std::string key)
    {
        // TODO what if X11 isn't loaded?
        uint32_t result = (uint32_t) XStringToKeysym(key.c_str());
        if (!result)
        {
            Logger::err("invalid key");
        }
        return result;
    }

    bool isKeyPressedX11(uint32_t ks)
    {
        static int usesX11 = -1;

        static std::unique_ptr<Display, std::function<void(Display*)>> display;

        if (usesX11 < 0)
        {
            const char* disVar = getenv("DISPLAY");
            if (!disVar || !std::strcmp(disVar, ""))
            {
                usesX11 = 0;

                // Check what we know about the session (surface evidence beats env)
                if (isWaylandSession())
                {
                    Logger::warn("vkBasalt overlay: Running on Wayland without X11 support.");
                    Logger::warn("Hotkeys and overlay input will not work.");
                    Logger::warn("Please use XWayland by ensuring DISPLAY environment variable is set.");
                }
                else
                {
                    Logger::debug("no X11 support");
                }
            }
            else
            {
                display = std::unique_ptr<Display, std::function<void(Display*)>>(XOpenDisplay(disVar), [](Display* d) { XCloseDisplay(d); });
                usesX11 = 1;
                Logger::debug("X11 keyboard support initialized");
            }
        }

        if (!usesX11)
        {
            return false;
        }

        char keys_return[32];

        beginOverlayPolling();
        XQueryKeymap(display.get(), keys_return);
        endOverlayPolling();

        KeyCode kc2 = XKeysymToKeycode(display.get(), (KeySym) ks);

        return !!(keys_return[kc2 >> 3] & (1 << (kc2 & 7)));
    }

    // Helper to process a keycode and update state
    static void processKeycode(KeyCode keycode, unsigned int state)
    {
        KeySym keysym = XkbKeycodeToKeysym(kbDisplay, keycode, 0, 0);

        // Capture key name for keybind editor (skip modifier keys)
        if (keysym != XK_Shift_L && keysym != XK_Shift_R &&
            keysym != XK_Control_L && keysym != XK_Control_R &&
            keysym != XK_Alt_L && keysym != XK_Alt_R &&
            keysym != XK_Super_L && keysym != XK_Super_R)
        {
            const char* keyName = XKeysymToString(keysym);
            if (keyName)
                lastKeyNameAccumulator = keyName;
        }

        // Handle special keys
        if (keysym == XK_BackSpace) backspacePressed = true;
        else if (keysym == XK_Delete) deletePressed = true;
        else if (keysym == XK_Return || keysym == XK_KP_Enter) enterPressed = true;
        else if (keysym == XK_Left) leftPressed = true;
        else if (keysym == XK_Right) rightPressed = true;
        else if (keysym == XK_Up) upPressed = true;
        else if (keysym == XK_Down) downPressed = true;
        else if (keysym == XK_Home) homePressed = true;
        else if (keysym == XK_End) endPressed = true;
        else if (keysym == XK_Escape) escPressed = true;
        else if (keysym == XK_F1) f1Pressed = true;
        else if (keysym == XK_F2) f2Pressed = true;
        else if (keysym == XK_F3) f3Pressed = true;
        else if (keysym == XK_F4) f4Pressed = true;
        else
        {
            // Check shifted state (from event state or keyboard query)
            bool shifted = (state & ShiftMask) != 0;
            if (!shifted)
            {
                char keys[32];
                beginOverlayPolling();
                XQueryKeymap(kbDisplay, keys);
                endOverlayPolling();
                shifted = (keys[XKeysymToKeycode(kbDisplay, XK_Shift_L) >> 3] & (1 << (XKeysymToKeycode(kbDisplay, XK_Shift_L) & 7))) ||
                          (keys[XKeysymToKeycode(kbDisplay, XK_Shift_R) >> 3] & (1 << (XKeysymToKeycode(kbDisplay, XK_Shift_R) & 7)));
            }

            KeySym actualSym = XkbKeycodeToKeysym(kbDisplay, keycode, 0, shifted ? 1 : 0);
            if (actualSym >= 0x20 && actualSym <= 0x7E)
            {
                typedCharsAccumulator += (char)actualSym;
            }
        }
    }

    KeyboardState getKeyboardStateX11()
    {
        KeyboardState state;

        initKeyboardX11();
        if (!kbDisplay || !xiInitialized)
            return state;

        // Process keyboard events.
        // Bypass our own hooks for the whole drain: these events feed the overlay,
        // and an active blocking state would otherwise neutralize them (keycode 0,
        // raw detail zeroed) - see F-005 defect D2.
        beginOverlayPolling();
        while (XPending(kbDisplay) > 0)
        {
            XEvent ev;
            XNextEvent(kbDisplay, &ev);

            // Handle regular KeyPress events (from grab)
            if (ev.type == KeyPress)
            {
                processKeycode(ev.xkey.keycode, ev.xkey.state);
            }
            // Handle XInput2 raw events (normal operation)
            else if (ev.xcookie.type == GenericEvent && ev.xcookie.extension == xiOpcode &&
                XGetEventData(kbDisplay, &ev.xcookie))
            {
                if (ev.xcookie.evtype == XI_RawKeyPress)
                {
                    XIRawEvent* rawEvent = (XIRawEvent*)ev.xcookie.data;
                    processKeycode(rawEvent->detail, 0);
                }
                XFreeEventData(kbDisplay, &ev.xcookie);
            }
        }
        endOverlayPolling();

        state.typedChars = typedCharsAccumulator;
        state.lastKeyName = lastKeyNameAccumulator;
        state.backspace = backspacePressed;
        state.del = deletePressed;
        state.enter = enterPressed;
        state.left = leftPressed;
        state.right = rightPressed;
        state.up = upPressed;
        state.down = downPressed;
        state.home = homePressed;
        state.end = endPressed;
        state.esc = escPressed;
        state.f1 = f1Pressed;
        state.f2 = f2Pressed;
        state.f3 = f3Pressed;
        state.f4 = f4Pressed;

        // Reset accumulators
        typedCharsAccumulator.clear();
        lastKeyNameAccumulator.clear();
        backspacePressed = false;
        deletePressed = false;
        enterPressed = false;
        leftPressed = false;
        rightPressed = false;
        upPressed = false;
        downPressed = false;
        homePressed = false;
        endPressed = false;
        escPressed = false;
        f1Pressed = false;
        f2Pressed = false;
        f3Pressed = false;
        f4Pressed = false;

        return state;
    }

    void* getKeyboardDisplay()
    {
        initKeyboardX11();
        return kbDisplay;
    }

    static void initXFixes()
    {
        if (!kbDisplay || xfixesAvailable)
            return;

        if (XFixesQueryExtension(kbDisplay, &xfixesEventBase, &xfixesErrorBase))
        {
            xfixesAvailable = true;
            Logger::debug("XFixes extension available for cursor hiding");
        }
    }

    // grabInputX11: Hide system cursor and mark overlay as active.
    // Input blocking itself is handled by the x11_hook.cpp LD_PRELOAD hooks
    // (XNextEvent, XQueryPointer, XQueryKeymap, XGetEventData).
    // We intentionally do NOT call XGrabPointer / XGrabKeyboard here because:
    //   1. Wine often already holds a pointer grab (cursor-lock for camera).
    //      Grabbing over it causes GrabNotViewable / AlreadyGrabbed failures.
    //   2. GrabModeSync freezes the pointer event queue, requiring XAllowEvents
    //      to be called every frame — complex and fragile.
    //   3. The hook-based approach works without any OS-level grab.
    void grabInputX11()
    {
        initKeyboardX11();
        if (!kbDisplay || inputGrabbed)
            return;

        initXFixes();

        Window grabWin = DefaultRootWindow(kbDisplay);

        if (xfixesAvailable)
        {
            XFixesHideCursor(kbDisplay, grabWin);
            cursorHidden = true;
            Logger::debug("System cursor hidden (XFixes)");
        }
        else
        {
            // Fallback: invisible cursor via empty pixmap
            char empty_bitmap[] = {0, 0, 0, 0, 0, 0, 0, 0};
            Pixmap empty_pixmap = XCreateBitmapFromData(kbDisplay, grabWin, empty_bitmap, 8, 8);
            if (empty_pixmap != None)
            {
                XColor black = {0};
                Cursor invisible_cursor = XCreatePixmapCursor(kbDisplay, empty_pixmap, empty_pixmap, &black, &black, 0, 0);
                if (invisible_cursor != None)
                {
                    XDefineCursor(kbDisplay, grabWin, invisible_cursor);
                    XFreeCursor(kbDisplay, invisible_cursor);
                    cursorHidden = true;
                    Logger::debug("System cursor hidden (invisible cursor fallback)");
                }
                XFreePixmap(kbDisplay, empty_pixmap);
            }
        }

        inputGrabbed = true;
        Logger::debug("Input blocking active (hook-based; cursor hidden)");
    }

    // ungrabInputX11: Show system cursor and release overlay's input-active state.
    void ungrabInputX11()
    {
        if (!kbDisplay || !inputGrabbed)
            return;

        if (cursorHidden)
        {
            if (xfixesAvailable)
            {
                XFixesShowCursor(kbDisplay, DefaultRootWindow(kbDisplay));
            }
            else
            {
                // Restore default cursor on root window and focused window
                Window rootWin = DefaultRootWindow(kbDisplay);
                XUndefineCursor(kbDisplay, rootWin);

                Window focusedWin = None;
                int revert = 0;
                XGetInputFocus(kbDisplay, &focusedWin, &revert);
                if (focusedWin != None && focusedWin != PointerRoot && focusedWin != rootWin)
                    XUndefineCursor(kbDisplay, focusedWin);
            }
            cursorHidden = false;
            Logger::debug("Cursor restored");
        }

        XFlush(kbDisplay);
        inputGrabbed = false;
        Logger::debug("Input blocking released (cursor shown; hooks remain passive)");
    }

    bool isInputGrabbedX11()
    {
        return isInputGrabbedX11_internal();
    }

} // namespace vkBasalt
