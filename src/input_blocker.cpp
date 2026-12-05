#include "input_blocker.hpp"
#include "logger.hpp"

namespace vkBasalt
{
    static bool blockingEnabled = false;  // From config
    static bool shouldBlock = false;      // Current blocking state

    void initInputBlocker(bool enabled)
    {
        blockingEnabled = enabled;
        // Preserve `shouldBlock`: this runs on every settings save (auto-apply).
        // Resetting it here silently disengaged blocking while the overlay stayed
        // open (F-005 round 9: re-enabling overlayBlockInput also required closing
        // and reopening the overlay).

        if (enabled)
        {
            Logger::debug("Input blocking initialized (ImGui-based)");
        }
        else
        {
            Logger::debug("Input blocking disabled");
        }
    }

    void setInputBlocked(bool block)
    {
        if (!blockingEnabled)
            return;

        if (shouldBlock == block)
            return;

        shouldBlock = block;
        
        // Note: Actual blocking is handled by ImGui's WantCaptureMouse/Keyboard
        // This just tracks the desired state
        Logger::debug(std::string("Input blocking ") + (block ? "requested" : "released"));
    }

    bool isInputBlocked()
    {
        return blockingEnabled && shouldBlock;
    }
}
