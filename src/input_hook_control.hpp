#ifndef INPUT_HOOK_CONTROL_HPP_INCLUDED
#define INPUT_HOOK_CONTROL_HPP_INCLUDED

// Layer-side shims for the hooks-library boundary (F-006). The X11
// interpositions and the blocking state live in libvkbasalt-hooks.so
// (preloaded); this header keeps the historic vkBasalt::* names so the layer
// call sites compile unchanged. The C API is consumed through WEAK symbols:
// without the hooks library preloaded every shim degrades to a no-op
// (Launch-12 mode: layer renders, effects run, blocking is off).

extern "C" {
__attribute__((weak, visibility("default"))) void vkbasalt_hooks_set_overlay_active(int active);
__attribute__((weak, visibility("default"))) void vkbasalt_hooks_init_input_blocker(int enabled);
__attribute__((weak, visibility("default"))) void vkbasalt_hooks_set_input_blocked(int blocked);
__attribute__((weak, visibility("default"))) int  vkbasalt_hooks_is_input_blocked(void);
__attribute__((weak, visibility("default"))) void vkbasalt_hooks_begin_overlay_polling(void);
__attribute__((weak, visibility("default"))) void vkbasalt_hooks_end_overlay_polling(void);
}

namespace vkBasalt
{
    inline void setOverlayActive(bool active)
    {
        if (vkbasalt_hooks_set_overlay_active)
            vkbasalt_hooks_set_overlay_active(active ? 1 : 0);
    }

    inline void initInputBlocker(bool enabled)
    {
        if (vkbasalt_hooks_init_input_blocker)
            vkbasalt_hooks_init_input_blocker(enabled ? 1 : 0);
    }

    inline void setInputBlocked(bool blocked)
    {
        if (vkbasalt_hooks_set_input_blocked)
            vkbasalt_hooks_set_input_blocked(blocked ? 1 : 0);
    }

    inline bool isInputBlocked()
    {
        return vkbasalt_hooks_is_input_blocked && vkbasalt_hooks_is_input_blocked() != 0;
    }

    inline void beginOverlayPolling()
    {
        if (vkbasalt_hooks_begin_overlay_polling)
            vkbasalt_hooks_begin_overlay_polling();
    }

    inline void endOverlayPolling()
    {
        if (vkbasalt_hooks_end_overlay_polling)
            vkbasalt_hooks_end_overlay_polling();
    }
} // namespace vkBasalt

#endif // INPUT_HOOK_CONTROL_HPP_INCLUDED
