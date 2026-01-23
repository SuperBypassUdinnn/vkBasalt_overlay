#include "session_detector.hpp"

#include <cstdlib>
#include <cstring>

namespace vkBasalt
{
    SessionType detectSessionType()
    {
        // Check environment variables
        const char* sessionType = std::getenv("XDG_SESSION_TYPE");
        const char* waylandDisplay = std::getenv("WAYLAND_DISPLAY");
        const char* x11Display = std::getenv("DISPLAY");

        // XWayland: Both WAYLAND_DISPLAY and DISPLAY are set
        if (waylandDisplay && *waylandDisplay && x11Display && *x11Display)
        {
            return SessionType::XWayland;
        }

        // Pure Wayland: Only WAYLAND_DISPLAY is set, or XDG_SESSION_TYPE is wayland
        if ((waylandDisplay && *waylandDisplay) || 
            (sessionType && std::strcmp(sessionType, "wayland") == 0))
        {
            // If no X11 DISPLAY, it's pure Wayland
            if (!x11Display || !*x11Display)
            {
                return SessionType::Wayland;
            }
        }

        // X11: DISPLAY is set
        if (x11Display && *x11Display)
        {
            // Double-check it's not XWayland by verifying no Wayland
            if (!waylandDisplay || !*waylandDisplay)
            {
                return SessionType::X11;
            }
        }

        // Unable to determine
        return SessionType::Unknown;
    }

    const char* sessionTypeToString(SessionType type)
    {
        switch (type)
        {
            case SessionType::X11:
                return "X11";
            case SessionType::XWayland:
                return "XWayland";
            case SessionType::Wayland:
                return "Wayland";
            case SessionType::Unknown:
                return "Unknown";
            default:
                return "Invalid";
        }
    }

    bool isWaylandSession()
    {
        SessionType type = detectSessionType();
        return type == SessionType::Wayland || type == SessionType::XWayland;
    }

    bool isXWaylandSession()
    {
        return detectSessionType() == SessionType::XWayland;
    }

} // namespace vkBasalt
