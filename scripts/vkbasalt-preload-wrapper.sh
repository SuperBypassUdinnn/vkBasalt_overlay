#!/usr/bin/env bash
# vkbasalt-preload-wrapper - Steam launch-options shim for vkBasalt_overlay
# (F-006 / issue #26).
#
# Why this exists: Steam injects gameoverlayrenderer.so through LD_PRELOAD and
# only activates controller feeding for an app whose process carries that
# injection. A plain `LD_PRELOAD=...` assignment in Steam launch options
# REPLACES Steam's value, silently killing gamepad input in the game. This
# wrapper APPENDS the X11 hooks library to whatever LD_PRELOAD already
# contains (appending is required: every interposer's dlsym(RTLD_NEXT) must
# terminate in libc, not cycle through another interposer's dlsym hook), and
# absorbs the MangoHud wrapper's shim + MANGOHUD=1 so the standalone `mangohud`
# command - whose `echo | grep` pipeline deadlocks under Steam's launch
# environment - is never needed.
#
# Usage (Steam launch options):
#   gamemoderun vkbasalt-preload-wrapper %command%
# Optional environment:
#   VKBASALT_HOOKS_LIB=/path/to/libvkbasalt-hooks.so   (default /usr/lib/libvkbasalt-hooks.so)
#   VKBASALT_HOOKS_PREPEND=1                           (prepend instead of append;
#                                                       append is the safe default:
#                                                       with the hooks library LAST
#                                                       every interposer's
#                                                       dlsym(RTLD_NEXT) resolution
#                                                       terminates in libc instead
#                                                       of cycling through another
#                                                       interposer's dlsym hook)
#   VKBASALT_WRAPPER_MANGOHUD=0                        (skip the MangoHud shim
#                                                       + MANGOHUD=1 injection)
#   VKBASALT_LOG_FILE=<file>                           (captures the launch tree's
#                                                       stdout+stderr into
#                                                       <file>.launch)
set -u

HOOKS="${VKBASALT_HOOKS_LIB:-/usr/lib/libvkbasalt-hooks.so}"
if [ ! -f "$HOOKS" ]; then
    echo "vkbasalt-preload-wrapper: hooks library not found: $HOOKS" >&2
fi

if [ "${VKBASALT_HOOKS_PREPEND:-0}" = "1" ]; then
    export LD_PRELOAD="$HOOKS${LD_PRELOAD:+:$LD_PRELOAD}"
else
    export LD_PRELOAD="${LD_PRELOAD:+$LD_PRELOAD:}$HOOKS"
fi

# MangoHud integration without /usr/bin/mangohud: that wrapper script's
# `echo | grep -q cs2.sh` pipeline deadlocks under Steam's launch environment
# (the shell keeps the pipe write-end open while waiting for grep, which waits
# for EOF - observed via strace, issue #26 follow-up). Replicate its effect
# directly: append the shim with the literal $LIB placeholder (expanded by the
# dynamic linker per architecture) and set MANGOHUD=1.
if [ "${VKBASALT_WRAPPER_MANGOHUD:-1}" = "1" ] && [ -f /usr/lib/mangohud/libMangoHud_shim.so ]; then
    MANGOHUD_SHIM='/usr/$LIB/mangohud/libMangoHud_shim.so'
    case ":${LD_PRELOAD-}:" in
        (*:"$MANGOHUD_SHIM":*) ;;
        (*)
            export LD_PRELOAD="${LD_PRELOAD:+$LD_PRELOAD:}${MANGOHUD_SHIM}"
            ;;
    esac
    export MANGOHUD=1
fi

if [ -n "${VKBASALT_LOG_FILE:-}" ]; then
    exec &>>"${VKBASALT_LOG_FILE}.launch"
    echo "=== launch $(date) preload=$LD_PRELOAD ==="
fi

# Deep-dive mode (diagnostics): VKBASALT_WRAPPER_STRACE=1 records the syscall
# trace of the whole launch tree into <VKBASALT_LOG_FILE>.strace.
if [ "${VKBASALT_WRAPPER_STRACE:-0}" = "1" ] && [ -n "${VKBASALT_LOG_FILE:-}" ] && command -v strace >/dev/null 2>&1; then
    exec strace -f -tt -T -o "${VKBASALT_LOG_FILE}.strace" "$@"
fi
exec "$@"
