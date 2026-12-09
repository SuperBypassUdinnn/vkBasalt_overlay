// Purpose: Implementation of the kernel-evdev pointer capture (F-007); the
//          boundary contract and rationale live in evdev_cursor.hpp.
// Data & Logic Flow: initEvdevCursor walks /dev/input/event*, opens every
//          EV_REL-capable node and starts a joinable reader thread (an atexit
//          backstop plus shutdownEvdevCursor join it before any static can
//          tear down). The thread poll()s the devices on a 4 ms budget and
//          drains every batch: read while blocking -> integrated into the
//          virtual cursor (velocity-based adaptive gain, per-batch dt); read
//          while unblocked or straddling the unblocked->blocking transition ->
//          discarded (those deltas were already consumed by the live X
//          cursor). The capture is therefore decoupled from the overlay's
//          frame cadence: no lost deltas on frame hitches and an always-
//          fresh position. The overlay's pollEvdevVirtualCursor never
//          touches the devices - it seeds/resyncs the shared state and
//          samples the thread-integrated position under a mutex. SYN_DROPPED
//          resyncs by discarding until the next SYN_REPORT.
// Key Components: EvdevDevice (fd + resync flag), isRelCapable, openDevice,
//          readerThread + shutdownEvdevCursor (stop atomic, join, fd close),
//          the s_devices list (thread-owned while the thread runs), the
//          mutex-guarded s_cursor*/s_wheelPending state, s_threadBlocking.
#include "evdev_cursor.hpp"
#include "logger.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>


namespace vkBasalt
{
    namespace
    {
        struct EvdevDevice
        {
            int  fd     = -1;
            bool resync = false; // discard events until the next SYN_REPORT
        };

        std::vector<EvdevDevice> s_devices; // thread-owned while the thread runs
        bool s_initialized = false;
        bool s_warnedEmpty = false;
        bool s_threadStarted = false;
        std::thread s_thread;
        std::atomic<bool> s_stop{false};

        // Shared cursor state: the reader thread integrates, the overlay frame
        // path seeds/resyncs/samples. Everything below s_lock is only touched
        // under it.
        std::mutex s_lock;
        double s_cursorX      = 0.0;
        double s_cursorY      = 0.0;
        float  s_wheelPending = 0.0f;
        bool   s_seeded       = false;

        // Cross-thread flags and tuning.
        std::atomic<bool>  s_threadBlocking{false}; // integrate vs drain-discard
        std::atomic<int>   s_clampW{0};
        std::atomic<int>   s_clampH{0};
        std::atomic<float> s_accelStrength{1.0f};

        void warnEmptyOnce()
        {
            if (s_warnedEmpty)
                return;
            s_warnedEmpty = true;
            Logger::warn("evdev cursor: no readable EV_REL input device - the overlay cursor stays pinned while blocking (add the user to the input group)");
        }

        bool isRelCapable(int fd)
        {
            unsigned char evBits[(EV_MAX + 7) / 8]   = {};
            unsigned char relBits[(REL_MAX + 7) / 8] = {};

            if (ioctl(fd, EVIOCGBIT(0, sizeof(evBits)), evBits) < 0)
                return false;
            if (!(evBits[EV_REL / 8] & (1u << (EV_REL % 8))))
                return false;
            if (ioctl(fd, EVIOCGBIT(EV_REL, sizeof(relBits)), relBits) < 0)
                return false;

            return (relBits[REL_X / 8] & (1u << (REL_X % 8))) || (relBits[REL_Y / 8] & (1u << (REL_Y % 8)));
        }

        void openDevice(const std::string& path)
        {
            // O_RDONLY|O_NONBLOCK: drain-only reads. Never EVIOCGRAB - the
            // compositor keeps its own stream (multiple evdev readers are
            // legal, and grabbing would freeze the whole desktop).
            int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0)
                return; // permissions or busy - covered by the empty summary
            if (!isRelCapable(fd))
            {
                close(fd);
                return;
            }

            EvdevDevice device;
            device.fd = fd;
            s_devices.push_back(device);
        }

        // Integrate one drained batch into the virtual cursor (called under
        // s_lock, only while blocking). dt is the seconds since the previous
        // integrated batch, used by the velocity-based acceleration gain.
        void integrateBatch(double dx, double dy, double wheel, double dt)
        {
            s_wheelPending += (float) wheel;

            if (dx == 0.0 && dy == 0.0)
                return;

            double gain = 1.0;
            float accel = s_accelStrength.load(std::memory_order_relaxed);
            if (accel > 0.0f)
            {
                // F-007 iteration 2: 1:1 below kVelLow units/s, linear ramp up
                // to (1 + accelStrength) at kVelHigh and beyond. With the
                // reader thread the speed is measured per device batch (~4 ms),
                // i.e. the true device velocity instead of a frame-quantized
                // approximation.
                constexpr double kVelLow  = 250.0;  // device units/s: 1:1 below
                constexpr double kVelHigh = 1800.0; // device units/s: full gain
                double speed = std::sqrt(dx * dx + dy * dy) / dt;
                double t = (speed - kVelLow) / (kVelHigh - kVelLow);
                if (t < 0.0)
                    t = 0.0;
                if (t > 1.0)
                    t = 1.0;
                gain = 1.0 + (double) accel * t;
            }

            s_cursorX += dx * gain;
            s_cursorY += dy * gain;

            int w = s_clampW.load(std::memory_order_relaxed);
            int h = s_clampH.load(std::memory_order_relaxed);
            if (w > 0)
            {
                if (s_cursorX < 0.0)
                    s_cursorX = 0.0;
                if (s_cursorX > w - 1.0)
                    s_cursorX = w - 1.0;
            }
            if (h > 0)
            {
                if (s_cursorY < 0.0)
                    s_cursorY = 0.0;
                if (s_cursorY > h - 1.0)
                    s_cursorY = h - 1.0;
            }
        }

        // The reader thread: poll all fds with a small budget, drain every
        // batch, integrate while blocking and discard otherwise. A batch that
        // straddles the unblocked->blocking transition is discarded too - its
        // deltas were consumed by the live X cursor before the overlay opened.
        void readerThread()
        {
            using Clock = std::chrono::steady_clock;
            Clock::time_point lastIntegrate = Clock::now();

            std::vector<struct pollfd> pfds;
            while (!s_stop.load(std::memory_order_relaxed))
            {
                pfds.clear();
                for (const EvdevDevice& device : s_devices)
                    if (device.fd >= 0)
                        pfds.push_back({device.fd, POLLIN, 0});
                ::poll(pfds.data(), (nfds_t) pfds.size(), 4);

                bool blockingBefore = s_threadBlocking.load(std::memory_order_relaxed);

                double dx = 0.0, dy = 0.0, wheel = 0.0;
                bool moved = false;

                for (EvdevDevice& device : s_devices)
                {
                    if (device.fd < 0)
                        continue;

                    while (true)
                    {
                        input_event events[32];
                        ssize_t n = read(device.fd, events, sizeof(events));
                        if (n < 0)
                        {
                            if (errno == EAGAIN || errno == EINTR)
                                break;
                            // Device gone (unplug): drop it for the session.
                            close(device.fd);
                            device.fd = -1;
                            break;
                        }
                        if (n == 0 || n < (ssize_t) sizeof(input_event))
                            break; // EOF or partial event: wait for the next round

                        const size_t count = n / sizeof(input_event);
                        for (size_t i = 0; i < count; ++i)
                        {
                            const input_event& ev = events[i];

                            if (device.resync)
                            {
                                if (ev.type == EV_SYN && ev.code == SYN_REPORT)
                                    device.resync = false;
                                continue;
                            }
                            if (ev.type == EV_SYN && ev.code == SYN_DROPPED)
                            {
                                // Kernel buffer overflow: buffered deltas were
                                // lost. Drop the rest of this packet, resync on
                                // the next report.
                                device.resync = true;
                                continue;
                            }

                            if (ev.type != EV_REL || ev.value == 0)
                                continue;

                            if (ev.code == REL_X)
                            {
                                dx += ev.value;
                                moved = true;
                            }
                            else if (ev.code == REL_Y)
                            {
                                dy += ev.value;
                                moved = true;
                            }
                            else if (ev.code == REL_WHEEL)
                            {
                                wheel += (ev.value > 0) ? 1.0 : -1.0;
                            }
                            // REL_WHEEL_HI_RES (hi-res wheels) and REL_HWHEEL
                            // are deliberately ignored in v1: consuming them
                            // alongside the legacy REL_WHEEL notch would
                            // double-count every step.
                        }
                    }
                }

                bool blockingAfter = s_threadBlocking.load(std::memory_order_relaxed);
                if (!blockingAfter)
                    continue; // unblocked: keep the queues empty, discard all
                if (!blockingBefore)
                    continue; // the batch straddles the transition: discard
                if (!moved && wheel == 0.0)
                    continue;

                Clock::time_point now = Clock::now();
                double dt = std::chrono::duration<double>(now - lastIntegrate).count();
                lastIntegrate = now;
                if (dt < 0.001)
                    dt = 0.001;
                if (dt > 0.1)
                    dt = 0.1;

                std::lock_guard<std::mutex> lk(s_lock);
                if (!s_seeded)
                    continue; // waiting for the overlay's transition seed
                integrateBatch(dx, dy, wheel, dt);
            }
        }
    }

    void initEvdevCursor()
    {
        if (s_initialized)
            return;
        s_initialized = true;

        DIR* dir = opendir("/dev/input");
        if (!dir)
        {
            warnEmptyOnce();
            return;
        }

        while (dirent* entry = readdir(dir))
        {
            if (std::strncmp(entry->d_name, "event", 5) != 0)
                continue;
            openDevice(std::string("/dev/input/") + entry->d_name);
        }
        closedir(dir);

        if (s_devices.empty())
        {
            warnEmptyOnce();
            return;
        }
        Logger::debug("evdev cursor: capturing " + std::to_string(s_devices.size()) + " EV_REL device(s) (reader thread)");

        if (!s_threadStarted)
        {
            s_threadStarted = true;
            s_stop.store(false, std::memory_order_relaxed);
            s_thread = std::thread(readerThread);
            // Backstop: join the reader before static destruction at exit.
            std::atexit(shutdownEvdevCursor);
        }
    }

    void shutdownEvdevCursor()
    {
        if (!s_threadStarted)
            return;
        s_stop.store(true, std::memory_order_relaxed);
        if (s_thread.joinable())
            s_thread.join(); // the loop exits within one 4 ms poll budget
        for (EvdevDevice& device : s_devices)
            if (device.fd >= 0)
                close(device.fd);
        s_devices.clear();
        s_threadStarted = false;
        s_initialized = false; // a later device creation can re-enumerate
    }

    void setCursorAcceleration(float strength)
    {
        s_accelStrength.store(strength, std::memory_order_relaxed);
    }

    bool pollEvdevVirtualCursor(bool blocking, int* x, int* y, int width, int height, float* scroll)
    {
        if (scroll)
            *scroll = 0.0f;

        if (s_devices.empty())
            return false;

        std::lock_guard<std::mutex> lk(s_lock);

        if (!blocking)
        {
            // Unblocked: the real XQueryPointer position is live - track it so
            // the next blocking transition seeds from where the sprite is.
            s_threadBlocking.store(false, std::memory_order_relaxed);
            s_seeded = true;
            if (x) s_cursorX = *x;
            if (y) s_cursorY = *y;
            return false;
        }

        bool wasBlocking = s_threadBlocking.load(std::memory_order_relaxed);
        if (!wasBlocking || !s_seeded)
        {
            // Unblocked -> blocking transition: start from the position the
            // caller observed (the pinned sprite position under pointer lock).
            s_cursorX = x ? *x : 0.0;
            s_cursorY = y ? *y : 0.0;
            s_seeded  = true;
        }
        s_threadBlocking.store(true, std::memory_order_relaxed);
        s_clampW.store(width, std::memory_order_relaxed);
        s_clampH.store(height, std::memory_order_relaxed);

        if (x) *x = (int) std::lround(s_cursorX);
        if (y) *y = (int) std::lround(s_cursorY);
        if (scroll)
        {
            *scroll = s_wheelPending;
            s_wheelPending = 0.0f;
        }
        return true;
    }
}
