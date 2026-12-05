# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Cross-process input blocking: the overlay publishes its blocking state to
  `$XDG_RUNTIME_DIR/vkbasalt-block` and every wine process that loads the layer
  (including the desktop thread in explorer.exe) enforces it. This closes the
  camera/mouse leak when the overlay is open in pointer-lock gameplay (#6).
- XCB-level event interposition (`xcb_wait_for_event`, `xcb_poll_for_event`,
  `xcb_wait_for_special_event`, `xcb_poll_for_special_event`,
  `xcb_poll_for_reply`, `xcb_wait_for_reply`) applying the same blocking
  semantics inside the xcb buffers.
- Interposition of wine's scoped `dlsym(libx11, "XGetEventData")` lookup so the
  raw-event payload neutralization cannot be bypassed.
- XWayland E2E harness (`scripts/e2e/e2e_xwayland_blocking.sh`) with a
  `vkcube --wsi xlib` host and a key-event logger, plus the GenericEvent shell
  probe (`scripts/e2e/ge_shell_probe.c`).
- cppcheck dead-code gate in the verification pipeline; per-pid hook tracing
  and a GenericEvent evtype census for multi-process diagnosis.
- Repository governance: `.editorconfig`, CODEOWNERS, CHANGELOG,
  CONTRIBUTING, SECURITY policy, project-specific README.

### Fixed

- Overlay input leaking into the game while open: the desktop thread
  (explorer.exe) ran its own unblocked layer instance and forwarded mouse
  deltas into the session (#6).
- Key-state corruption around overlay open/close: keys held before opening
  stop cleanly (releases always pass), no stuck keys on close.
- Overlay keyboard navigation: arrows/Enter captured for the UI, F1-F4 switch
  docked windows, Esc re-focuses the current tab.
- Inert XGetEventData neutralization: hand-written XIRawEvent layouts shifted
  every field by 8 bytes; offsets are now verified against the system header.

### Known Limitations

- During pointer-lock gameplay the overlay cursor stays at the locked
  position: XWayland delivers relative motion outside X11, so the overlay is
  keyboard-navigable while blocking.
- Launchers that do not propagate `LD_PRELOAD` (e.g. Bottles) load the overlay
  as a Vulkan layer only; input blocking stays inactive (#21).
- The first input right after opening the overlay may leak while the blocking
  state propagates across wine's processes (#21).
