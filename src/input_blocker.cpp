#include "input_blocker.hpp"
#include "logger.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string>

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

    //////////////////////////////////////////////////////////////////////////////////////
    // Cross-process blocking state (F-005 round 19).
    //
    // wine's desktop thread lives in explorer.exe - a separate process whose own
    // layer instance never sees setInputBlocked(true), so its hooks forwarded the
    // raw mouse deltas into the session while the game-side hooks blocked
    // perfectly. The overlay instance publishes [magic, blocked, rootX, rootY]
    // to a file in XDG_RUNTIME_DIR (tmpfs); every other instance reads it with a
    // short cache TTL. The file's mtime doubles as a liveness stamp: a crashed
    // writer stops refreshing and readers fall back to unblocked after 3 s.

    static constexpr unsigned int kStateMagic  = 0x564B4231u; // "VKB1"
    static constexpr const char* kStateFileName = "vkbasalt-block";
    static constexpr double kReaderTtlSeconds   = 0.05;  // cache window per reader
    static constexpr double kStaleSeconds       = 3.0;   // writer heartbeat deadline

    static std::string stateFilePath()
    {
        const char* runtime = getenv("XDG_RUNTIME_DIR");
        if (runtime && runtime[0])
            return std::string(runtime) + "/" + kStateFileName;
        return std::string("/dev/shm/") + kStateFileName;
    }

    struct SharedStateCache
    {
        std::mutex mutex;
        bool valid = false;
        bool blocked = false;
        int rootX = 0;
        int rootY = 0;
        std::chrono::steady_clock::time_point lastCheck{};
    };

    static SharedStateCache s_cache;

    void publishBlockingState(bool blocked, int rootX, int rootY)
    {
        const std::string path = stateFilePath();
        const std::string tmp = path + ".tmp";

        FILE* f = fopen(tmp.c_str(), "wb");
        if (!f)
            return;

        unsigned int record[4] = {kStateMagic, blocked ? 1u : 0u,
                                  (unsigned int) rootX, (unsigned int) rootY};
        size_t written = fwrite(record, sizeof(record), 1, f);
        fclose(f);

        if (written != 1 || rename(tmp.c_str(), path.c_str()) != 0)
            unlink(tmp.c_str());
    }

    bool sharedBlockingState(int* rootX, int* rootY)
    {
        std::lock_guard<std::mutex> lock(s_cache.mutex);
        auto now = std::chrono::steady_clock::now();

        if (s_cache.valid &&
            std::chrono::duration<double>(now - s_cache.lastCheck).count() < kReaderTtlSeconds)
        {
            if (rootX) *rootX = s_cache.rootX;
            if (rootY) *rootY = s_cache.rootY;
            return s_cache.blocked;
        }

        s_cache.lastCheck = now;
        s_cache.blocked = false;

        const std::string path = stateFilePath();
        struct stat st{};
        if (stat(path.c_str(), &st) == 0)
        {
            double age = difftime(time(nullptr), st.st_mtime);
            if (age >= 0 && age <= kStaleSeconds)
            {
                FILE* f = fopen(path.c_str(), "rb");
                if (f)
                {
                    unsigned int record[4] = {0, 0, 0, 0};
                    if (fread(record, sizeof(record), 1, f) == 1 &&
                        record[0] == kStateMagic && record[1])
                    {
                        s_cache.blocked = true;
                        s_cache.rootX = (int) record[2];
                        s_cache.rootY = (int) record[3];
                    }
                    fclose(f);
                }
            }
        }

        s_cache.valid = true;
        if (rootX) *rootX = s_cache.rootX;
        if (rootY) *rootY = s_cache.rootY;
        return s_cache.blocked;
    }

    // F-005 round 19d: the desktop-thread instance (explorer.exe) receives the
    // raw motion events the game's connection never sees. It accumulates the
    // real pointer position and publishes it here; the overlay reads it while
    // blocking (its XQueryPointer is pinned by the game's pointer lock). The
    // last position stays valid indefinitely: when the mouse stops, the cursor
    // simply rests where it is.
    static constexpr unsigned int kCursorMagic = 0x564B4331u; // "VKC1"

    void publishOverlayCursor(int x, int y)
    {
        const std::string path = stateFilePath() + ".cursor";
        const std::string tmp = path + ".tmp";

        FILE* f = fopen(tmp.c_str(), "wb");
        if (!f)
            return;

        unsigned int record[3] = {kCursorMagic, (unsigned int) x, (unsigned int) y};
        size_t written = fwrite(record, sizeof(record), 1, f);
        fclose(f);

        if (written != 1 || rename(tmp.c_str(), path.c_str()) != 0)
            unlink(tmp.c_str());
    }

    bool publishedOverlayCursor(int* x, int* y)
    {
        const std::string path = stateFilePath() + ".cursor";
        FILE* f = fopen(path.c_str(), "rb");
        if (!f)
            return false;

        unsigned int record[3] = {0, 0, 0};
        bool ok = fread(record, sizeof(record), 1, f) == 1 &&
                  record[0] == kCursorMagic;
        fclose(f);

        if (ok)
        {
            // signed wrap is intentional: explorer may publish negative coords
            *x = (int) record[1];
            *y = (int) record[2];
        }
        return ok;
    }
}
