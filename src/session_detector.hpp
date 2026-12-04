#pragma once

namespace vkBasalt
{
    enum class SessionType
    {
        X11,        // Pure X11 session
        XWayland,   // Wayland with XWayland compatibility
        Wayland,    // Pure Wayland (no X11 support)
        Unknown     // Unable to detect
    };

    // Detect the current session type based on environment variables
    SessionType detectSessionType();

    // Convert session type to human-readable string
    const char* sessionTypeToString(SessionType type);

    // Quick check if running under any Wayland variant
    bool isWaylandSession();

    // Check if running under XWayland (has both Wayland and X11)
    bool isXWaylandSession();

    // What surface did the game actually create? First surface wins.
    // Surface evidence is authoritative: XWayland reports both WAYLAND_DISPLAY
    // and DISPLAY in the environment even though the game uses X11 surfaces.
    enum class SurfaceKind
    {
        None,       // No surface created yet
        Wayland,    // vkCreateWaylandSurfaceKHR
        Xlib,       // vkCreateXlibSurfaceKHR
        Xcb         // vkCreateXcbSurfaceKHR
    };

    // Called from the surface creation interceptors in basalt.cpp.
    // Locks the session type based on the surface the game created.
    void setSurfaceKind(SurfaceKind kind);

    // Returns the surface kind recorded so far (None before any surface creation)
    SurfaceKind getSurfaceKind();

} // namespace vkBasalt
