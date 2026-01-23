#include "input_blocker.hpp"
#include "logger.hpp"

namespace vkBasalt
{
    static bool blockingEnabled = false;  // From config
    static bool shouldBlock = false;      // Current blocking state

    void initInputBlocker(bool enabled)
    {
        blockingEnabled = enabled;
        shouldBlock = false;
        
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
