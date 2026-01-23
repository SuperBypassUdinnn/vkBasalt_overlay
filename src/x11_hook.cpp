#include "input_hook_control.hpp"
#include <X11/Xlib.h>
#include <dlfcn.h>
#include <cstring>

// Forward declarations - no includes needed to avoid X11 macro pollution
namespace vkBasalt {
    bool isOverlayActive();
    bool shouldBlockInput();
}

// Pointer ke fungsi asli X11
typedef int (*XNextEvent_ptr)(Display*, XEvent*);
typedef int (*XPeekEvent_ptr)(Display*, XEvent*);
typedef Bool (*XQueryPointer_ptr)(Display*, Window, Window*, Window*, int*, int*, int*, int*, unsigned int*);
typedef int (*XQueryKeymap_ptr)(Display*, char[32]);
typedef int (*XGrabPointer_ptr)(Display*, Window, Bool, unsigned int, int, int, Window, Cursor, Time);
typedef int (*XGrabKeyboard_ptr)(Display*, Window, Bool, int, int, Time);

static XNextEvent_ptr real_XNextEvent = nullptr;
static XPeekEvent_ptr real_XPeekEvent = nullptr;
static XQueryPointer_ptr real_XQueryPointer = nullptr;
static XQueryKeymap_ptr real_XQueryKeymap = nullptr;
static XGrabPointer_ptr real_XGrabPointer = nullptr;
static XGrabKeyboard_ptr real_XGrabKeyboard = nullptr;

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

// Fungsi untuk "mematikan" event agar game tidak merespon
void neutralizeEvent(XEvent* event)
{
    // Simpan tipe asli sebelum dimodifikasi
    int originalType = event->type;
    
    // Modifikasi berdasarkan tipe asli
    if (originalType == KeyPress || originalType == KeyRelease)
    {
        event->xkey.keycode = 0;
        event->xkey.state = 0;
    }
    else if (originalType == ButtonPress || originalType == ButtonRelease)
    {
        event->xbutton.button = 0;
        event->xbutton.state = 0;
    }
    else if (originalType == MotionNotify)
    {
        event->xmotion.state = 0;
    }
    
    // Ubah tipe menjadi ClientMessage (tidak akan di-process game)
    event->type = ClientMessage;
}

extern "C"
{

    // Hook XNextEvent (Fungsi utama loop event Wine/Proton)
    int XNextEvent(Display* display, XEvent* event_return)
    {
        if (!real_XNextEvent)
        {
            real_XNextEvent = (XNextEvent_ptr) dlsym(RTLD_NEXT, "XNextEvent");
        }

        int result = real_XNextEvent(display, event_return);

        // LOGIKA BLOCKING - neutralize input events jika overlay aktif
        // BYPASS: Jika ini adalah code overlay sendiri yang memanggilnya (sangat jarang, tapi buat aman)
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

    // Hook XPeekEvent
    int XPeekEvent(Display* display, XEvent* event_return)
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

    // Hook XQueryPointer - Wine/Proton polls mouse state with this
    Bool XQueryPointer(Display* display, Window w, Window* root_return, Window* child_return,
                       int* root_x_return, int* root_y_return, int* win_x_return, int* win_y_return,
                       unsigned int* mask_return)
    {
        if (!real_XQueryPointer)
        {
            real_XQueryPointer = (XQueryPointer_ptr) dlsym(RTLD_NEXT, "XQueryPointer");
        }

        Bool result = real_XQueryPointer(display, w, root_return, child_return,
                                         root_x_return, root_y_return, win_x_return, win_y_return,
                                         mask_return);

        // Block mouse button state when overlay is active and wants input
        // BYPASS: Allow if g_isOverlayPolling is true (our overlay code)
        if (!g_isOverlayPolling && vkBasalt::isOverlayActive() && vkBasalt::shouldBlockInput())
        {
            if (mask_return)
            {
                // Clear all mouse button bits (Button1Mask through Button5Mask)
                *mask_return &= ~(Button1Mask | Button2Mask | Button3Mask | Button4Mask | Button5Mask);
            }
        }

        return result;
    }

    // Hook XQueryKeymap - Wine/Proton polls keyboard state with this
    int XQueryKeymap(Display* display, char keys_return[32])
    {
        if (!real_XQueryKeymap)
        {
            real_XQueryKeymap = (XQueryKeymap_ptr) dlsym(RTLD_NEXT, "XQueryKeymap");
        }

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
    int XGrabPointer(Display* display, Window grab_window, Bool owner_events,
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
    int XGrabKeyboard(Display* display, Window grab_window, Bool owner_events,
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

} // extern "C"