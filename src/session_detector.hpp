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

} // namespace vkBasalt
