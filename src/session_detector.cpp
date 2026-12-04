#include "session_detector.hpp"

#include "logger.hpp"

#include <atomic>
#include <cstdlib>
#include <cstring>

namespace vkBasalt
{
    // What surface did the game actually create? First surface wins.
    static std::atomic<SurfaceKind> surfaceKind(SurfaceKind::None);

    void setSurfaceKind(SurfaceKind kind)
    {
        SurfaceKind expected = SurfaceKind::None;
        if (!surfaceKind.compare_exchange_strong(expected, kind))
            return;

        const char* waylandDisplay = std::getenv("WAYLAND_DISPLAY");
        bool onWaylandHost = waylandDisplay && *waylandDisplay;

        switch (kind)
        {
        case SurfaceKind::Xlib:
        case SurfaceKind::Xcb:
            if (onWaylandHost)
                Logger::info("X11/XCB Vulkan surface detected with WAYLAND_DISPLAY set - session: XWayland");
            else
                Logger::info("X11/XCB Vulkan surface detected - session: X11");
            break;
        case SurfaceKind::Wayland:
            Logger::info("Wayland Vulkan surface detected - session: Wayland native");
            break;
        default:
            break;
        }
    }

    SurfaceKind getSurfaceKind()
    {
        return surfaceKind.load();
    }

    SessionType detectSessionType()
    {
        // Surface evidence wins: it records what the game actually created
        SurfaceKind kind = getSurfaceKind();
        if (kind == SurfaceKind::Wayland)
            return SessionType::Wayland;
        if (kind == SurfaceKind::Xlib || kind == SurfaceKind::Xcb)
        {
            const char* waylandDisplay = std::getenv("WAYLAND_DISPLAY");
            return (waylandDisplay && *waylandDisplay) ? SessionType::XWayland : SessionType::X11;
        }

        // No surface yet: fall back to environment detection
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
