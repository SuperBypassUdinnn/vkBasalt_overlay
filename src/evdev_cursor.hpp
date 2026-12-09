// Purpose: Kernel-evdev pointer capture for the overlay's virtual cursor while
//          input blocking is active (F-007). Under XWayland pointer lock the X
//          server cursor sprite is pinned, so every X-side position source is
//          static (F-005 rounds 19b-19g); the only live source is the physical
//          device stream below the compositor.
// Data & Logic Flow: initEvdevCursor enumerates /dev/input/event* once, opens
//          every EV_REL-capable device (O_RDONLY|O_NONBLOCK, FD_CLOEXEC) and
//          starts a detached reader thread that poll()s the devices on a 4 ms
//          budget - decoupled from the overlay's frame cadence, so no deltas
//          are lost on frame hitches and the position is always fresh. The
//          thread integrates batches into a mutex-guarded virtual cursor only
//          while blocking; unblocked batches (and batches straddling the
//          unblocked->blocking transition) are discarded, because those deltas
//          were already consumed by the live X cursor. pollEvdevVirtualCursor
//          never touches the devices: it seeds/resyncs the shared state from
//          the caller's real XQueryPointer position and samples the thread-
//          integrated, window-clamped position. SYN_DROPPED discards until the
//          next SYN_REPORT (kernel buffer overflow: the lost deltas are
//          unrecoverable).
// Key Components: initEvdevCursor, shutdownEvdevCursor, setCursorAcceleration,
//          pollEvdevVirtualCursor, the readerThread (thread-owned device list).
#pragma once

namespace vkBasalt
{
    // Enumerate and open the EV_REL-capable input devices and start the reader
    // thread. Idempotent; logs one warning when no device can be opened (no
    // permission or none present), in which case the caller keeps the pre-F-007
    // pinned-cursor behavior.
    void initEvdevCursor();

    // Stop the reader thread and release the captured devices. Registered as
    // an atexit backstop by initEvdevCursor (so the thread is joined before
    // static destruction at exit); a later initEvdevCursor call (e.g. after
    // Vulkan device recreation) restarts the capture.
    void shutdownEvdevCursor();

    // Set the adaptive acceleration strength for the overlay cursor (F-007
    // iteration 2, read from `cursorAccel` in vkBasalt.conf at device creation).
    // 0 disables the curve (pure 1:1); 1.0 (default) doubles the gain at high
    // speed; values above scale proportionally.
    void setCursorAcceleration(float strength);

    // Sample the thread-integrated overlay cursor. With blocking == false the
    // call resyncs the shared state to *x/*y (the caller's real position) and
    // returns false. While blocking, *x/*y seed the cursor on the transition
    // and then receive the integrated, window-clamped position ([0,width) x
    // [0,height); width/height <= 0 skips the clamp). *scroll receives the
    // wheel notches accumulated since the previous call (+1 per notch up, -1
    // per notch down). Returns false when no evdev capture is available, in
    // which case the caller keeps the XQueryPointer position.
    bool pollEvdevVirtualCursor(bool blocking, int* x, int* y, int width, int height, float* scroll);
}
