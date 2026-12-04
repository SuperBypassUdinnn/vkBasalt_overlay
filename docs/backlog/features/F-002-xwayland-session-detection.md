# Feature Log: F-002 XWayland Session Detection

- **Parent Plan**: [`.planning/01-architecture-mvp.md`](../../../.planning/01-architecture-mvp.md)
- **Status**: Merged
- **Author**: AI Agent / Developer

## 1. Problem Statement & Scope

Input backends and session decisions used raw environment checks
(`WAYLAND_DISPLAY` / `XDG_SESSION_TYPE`). Wine and Proton create X11 Vulkan surfaces even
when `WAYLAND_DISPLAY` is set (XWayland), so env-only detection misreports the session and
can steer input and overlay behavior wrong. The patch originated in a Wayland-focused
sibling fork and was ported into this fork's architecture.

## 2. Implementation Checklist

- [x] Added `SurfaceKind` (None/Wayland/Xlib/Xcb) and `setSurfaceKind()` /
      `getSurfaceKind()` to `src/session_detector.{hpp,cpp}`; first surface wins,
      `std::atomic` storage.
- [x] `detectSessionType()` now prefers surface evidence over environment detection;
      env remains the fallback before any surface exists.
- [x] Intercepted `vkCreateWaylandSurfaceKHR`, `vkCreateXlibSurfaceKHR`,
      `vkCreateXcbSurfaceKHR` in `src/basalt.cpp` (forward-declared PFN types to avoid
      X11 header conflicts), registered in the `INTERCEPT_CALLS` instance chain.
- [x] `keyboard_input_x11.cpp` and `mouse_input.cpp` now consult
      `session_detector::isWaylandSession()` instead of duplicating env parsing.

## 3. Deliberate Limitations

- Proton/Wine games usually create **Win32** surfaces via winevulkan, so the interceptors
  stay dormant there and the environment fallback classifies XWayland correctly
  (`WAYLAND_DISPLAY` + `DISPLAY` both set). The surface signal is authoritative for
  native-Wayland clients and for cases where the environment lies.

## 4. Objective Verification Matrix

| Command | Result | Notes |
| :--- | :--- | :--- |
| `strings` on built `.so` | PASS | Contains `X11/XCB Vulkan surface detected`, `vkCreateXlibSurfaceKHR`, `vkCreateXcbSurfaceKHR`, `vkCreateWaylandSurfaceKHR` |
| Release build | PASS | Zero warnings in touched files |
| Manual smoke test | PASS | Genshin Impact via Proton: repeated alt-tab no longer crashes (crash previously correlated with resize/focus transitions) |

Commit: `2a927b2` (`feat(session): detect session type from Vulkan surface creation`).
