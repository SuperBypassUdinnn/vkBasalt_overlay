// Purpose: C boundary between the two F-006 shared objects - the preloaded
//          hooks library (X11 interpositions + input-blocking state) and the
//          Vulkan layer (loaded by the loader through its manifest).
// Data & Logic Flow: the layer pushes overlay visibility and blocking state
//          through these setters; the hooks read that state from their event
//          hooks and expose the polling-bypass flags back to the layer's own
//          input polling.
// Key Components: vkbasalt_hooks_set_overlay_active, _init_input_blocker,
//          _set_input_blocked, _is_input_blocked, _begin/_end_overlay_polling.
#ifndef VKBASALT_HOOKS_API_HPP_INCLUDED
#define VKBASALT_HOOKS_API_HPP_INCLUDED

// C boundary between libvkbasalt-hooks.so (preloaded; X11 interpositions +
// input-blocking state, F-006) and libvkbasalt-overlay.so (the Vulkan layer,
// loaded by the Vulkan loader through its implicit-layer manifest). The layer
// consumes this API through WEAK symbols: when the hooks library is not
// preloaded the symbols resolve to null and the layer-side shims in
// input_hook_control.hpp degrade to no-ops (Launch-12 mode: the layer renders
// and effects run, input blocking is off).

#ifdef __cplusplus
extern "C" {
#endif

// Layer pushes overlay visibility (any device's ImGui overlay visible).
void vkbasalt_hooks_set_overlay_active(int active);

// Input-blocking configuration, pushed from the layer settings.
void vkbasalt_hooks_init_input_blocker(int enabled);
void vkbasalt_hooks_set_input_blocked(int blocked);
int  vkbasalt_hooks_is_input_blocked(void);

// Bypass flags for the layer's own input polling: the layer's X11 calls run
// in this process too and must not be blocked by the hooks.
void vkbasalt_hooks_begin_overlay_polling(void);
void vkbasalt_hooks_end_overlay_polling(void);

#ifdef __cplusplus
}
#endif

#endif // VKBASALT_HOOKS_API_HPP_INCLUDED
