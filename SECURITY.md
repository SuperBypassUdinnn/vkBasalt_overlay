# Security Policy

## Scope

vkBasalt_overlay is a Vulkan implicit layer that interposes X11/XCB calls and
renders an in-game overlay. It runs inside game processes with the privileges
of the local user. It contains no network services and no persistent daemons.

## Supported versions

Only the latest `master` (and release branches cut from it) receives security
fixes.

## Reporting a vulnerability

Open a [security advisory](../../security/advisories/new) instead of a public
issue. Include:

- The affected commit or release.
- The attack path (local game, malicious layer JSON, crafted config).
- A minimal reproduction or PoC.

You will get an acknowledgment within a week. Fixes land on `master` and are
released as a patch tag once the advisory is published.

## Design notes for reviewers

- The layer hooks X11/XCB entry points in the game process; input captured by
  the overlay is never written to disk or sent anywhere.
- The shared blocking state file lives in `$XDG_RUNTIME_DIR` (user-owned
  tmpfs); a malformed or stale file degrades to "do not block".
- Layer JSON manifests are read from the standard Vulkan implicit layer
  directories and trusted at the same level as the Vulkan loader itself.
