#!/usr/bin/env python3
"""verify_pipeline.py - Automated quality verification runner for vkBasalt_overlay.

Fast mode (--fast): documentation drift gate + backlog parity gate.
Full mode: additionally configures and compiles the release build, then smoke-checks
the produced Vulkan layer (exported entry points + generated layer manifest JSON).

The runner is portable across Linux/macOS/Windows: all paths use pathlib, and Python
is invoked explicitly (python3 scripts/verify_pipeline.py on Linux/macOS,
python scripts/verify_pipeline.py on Windows).
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

failures = 0

BUILD_DIR = Path("build-verify")
LIB_PATH = BUILD_DIR / "src" / "libvkbasalt-overlay.so"
LAYER_JSON = BUILD_DIR / "config" / "vkBasalt-overlay.json"
REQUIRED_SYMBOLS = ("vkBasalt_GetInstanceProcAddr", "vkBasalt_GetDeviceProcAddr")
EXPECTED_LAYER_NAME = "VK_LAYER_VKBASALT_OVERLAY_post_processing"


def run_check(cmd: list[str], cwd: Path | None = None, name: str = "") -> bool:
    global failures
    label = name or " ".join(cmd)
    cwd_str = str(cwd) if cwd else "."
    print(f"[*] Running {label} in {cwd_str}...", flush=True)
    try:
        res = subprocess.run(cmd, check=False, cwd=cwd, text=True, capture_output=True)
    except FileNotFoundError:
        print(f"[WARN] Command {cmd[0]} not found. Skipping {label}.")
        return True
    if res.returncode != 0:
        print(f"[FAIL] {label} failed with code {res.returncode}:", file=sys.stderr)
        for stream in (res.stdout, res.stderr):
            if stream:
                print(stream, file=sys.stderr)
        failures += 1
        return False
    print(f"[PASS] {label}")
    return True


def output_of(cmd: list[str], cwd: Path | None = None) -> str:
    res = subprocess.run(cmd, check=False, cwd=cwd, text=True, capture_output=True)
    return res.stdout if res.returncode == 0 else ""


def check_doc_drift() -> None:
    doc_check = Path("scripts/doc_drift_check.py")
    if doc_check.exists():
        run_check([sys.executable, str(doc_check), "--check"], name="doc drift check")
    else:
        print("[WARN] scripts/doc_drift_check.py not found. Skipping documentation drift gate.")


def check_backlog_parity() -> None:
    sync_check = Path("scripts/sync_backlog_status.py")
    if sync_check.exists():
        run_check([sys.executable, str(sync_check), "--check"], name="backlog parity check")
    else:
        print("[WARN] scripts/sync_backlog_status.py not found. Skipping backlog parity gate.")


def find_compile_commands() -> Path | None:
    for candidate in (BUILD_DIR, Path("build-xwayland"), Path("build-release")):
        db = candidate / "compile_commands.json"
        if db.exists():
            return db
    return None


def run_dead_code(fast: bool) -> None:
    """C/C++ dead-code gate (scaffolding): cppcheck via compile_commands.

    Fast mode reports findings as warnings and never blocks; full mode blocks.
    Findings are counted from cppcheck's [file:line] output lines so the exit
    code stays independent of --error-exitcode semantics.
    """
    global failures

    cppcheck = shutil.which("cppcheck")
    if not cppcheck:
        print("[WARN] cppcheck not found. Skipping dead-code gate (install cppcheck).")
        return

    db = find_compile_commands()
    if not db:
        print("[WARN] No compile_commands.json found. Skipping dead-code gate.")
        return

    print(f"[*] Running cppcheck dead-code gate ({db})...", flush=True)
    suppressions = Path(".cppcheck-suppressions")
    cmd = [cppcheck, f"--project={db}", "--enable=warning,unusedFunction",
           "--inline-suppr", "--quiet"]
    if suppressions.exists():
        cmd += [f"--suppressions-list={suppressions}"]
    res = subprocess.run(cmd, check=False, text=True, capture_output=True)
    output = (res.stdout or "") + (res.stderr or "")
    findings = [ln for ln in output.splitlines() if ln.startswith("[") and ": note:" not in ln]

    if not findings:
        print("[PASS] cppcheck dead-code gate (no findings)")
        return

    for line in findings[:40]:
        print(f"    {line}", file=sys.stderr)
    if len(findings) > 40:
        print(f"    ... and {len(findings) - 40} more", file=sys.stderr)

    if fast:
        print(f"[WARN] cppcheck found {len(findings)} issue(s) (non-blocking in --fast).")
    else:
        print(f"[FAIL] cppcheck found {len(findings)} issue(s).", file=sys.stderr)
        failures += 1


def build_release_layer() -> None:
    meson = shutil.which("meson")
    ninja = shutil.which("ninja")
    if not meson or not ninja:
        print("[WARN] meson/ninja not found. Skipping build gate (CI runs it in a container).")
        return

    if BUILD_DIR.exists():
        run_check([ninja, "-C", str(BUILD_DIR)], name="ninja build (existing build dir)")
    else:
        ok = run_check(
            [meson, "setup", "--buildtype=release", "--prefix=/usr", str(BUILD_DIR)],
            name="meson setup (release)",
        )
        if ok:
            run_check([ninja, "-C", str(BUILD_DIR)], name="ninja build (release)")


def smoke_check_layer() -> None:
    global failures

    if not LIB_PATH.exists():
        if shutil.which("meson") and shutil.which("ninja"):
            print(f"[FAIL] Built layer not found: {LIB_PATH}", file=sys.stderr)
            failures += 1
        else:
            print(f"[WARN] Built layer not found: {LIB_PATH} (no build toolchain).")
        return

    print(f"[*] Smoke-checking {LIB_PATH}...")
    nm = shutil.which("nm")
    if nm:
        symbols = output_of([nm, "-D", "--defined-only", str(LIB_PATH)])
        missing = [s for s in REQUIRED_SYMBOLS if s not in symbols]
        if missing:
            print(f"[FAIL] Missing exported symbols: {missing}", file=sys.stderr)
            failures += 1
        else:
            print(f"[PASS] Exported symbols present: {', '.join(REQUIRED_SYMBOLS)}")
    else:
        print("[WARN] nm not found. Skipping symbol smoke check.")

    if LAYER_JSON.exists():
        try:
            manifest = json.loads(LAYER_JSON.read_text(encoding="utf-8"))
            layer_name = manifest.get("layer", {}).get("name", "")
            if layer_name != EXPECTED_LAYER_NAME:
                print(
                    f"[FAIL] Layer name mismatch: expected {EXPECTED_LAYER_NAME}, got {layer_name}",
                    file=sys.stderr,
                )
                failures += 1
            else:
                print(f"[PASS] Layer manifest valid: {layer_name}")
        except (json.JSONDecodeError, OSError) as exc:
            print(f"[FAIL] Layer manifest unreadable: {exc}", file=sys.stderr)
            failures += 1
    else:
        print(f"[WARN] Layer manifest not found at {LAYER_JSON} (built with with_json=false?)")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Automated quality verification pipeline."
    )
    parser.add_argument(
        "--fast", action="store_true", help="Fast iteration mode (skips the build gate)"
    )
    parser.add_argument(
        "--skip-vuln", action="store_true", help="Skip vulnerability scanning"
    )
    args = parser.parse_args()

    check_doc_drift()
    check_backlog_parity()
    run_dead_code(fast=args.fast)

    if not args.fast:
        build_release_layer()
        smoke_check_layer()

    if failures > 0:
        print(f"\nVerification FAILED with {failures} error(s).", file=sys.stderr)
        return 1
    print("\nAll verification checks PASSED successfully.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
