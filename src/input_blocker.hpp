#pragma once

namespace vkBasalt
{
    // Call once at startup with config value
    void initInputBlocker(bool enabled);

    void setInputBlocked(bool blocked);
    bool isInputBlocked();

    // F-005 round 19: the blocking state must reach EVERY layer instance -
    // wine's desktop thread (explorer.exe) pumps root-window/raw events in a
    // SEPARATE PROCESS whose own isInputBlocked() is always false, so it
    // forwarded real mouse deltas into the session while the game-side hooks
    // were fully blocking (the camera leak). The overlay instance publishes
    // the state (plus the frozen cursor snapshot) to a small file in
    // XDG_RUNTIME_DIR; every other instance reads it with a short TTL.
    void publishBlockingState(bool blocked, int rootX, int rootY);
    bool sharedBlockingState(int* rootX = nullptr, int* rootY = nullptr);

    // F-005 round 19c: the overlay's virtual cursor position, accumulated by
    // x11_hook.cpp from the XI2 raw motion events (defined in x11_hook.cpp).
    bool overlayVirtualCursor(int* x, int* y);

    // F-005 round 19d: the desktop-thread instance (explorer.exe) is the one
    // that actually receives the raw motion events; it publishes the real
    // pointer position to a second shared file and the overlay reads it.
    void publishOverlayCursor(int x, int y);
    bool publishedOverlayCursor(int* x, int* y);
}
