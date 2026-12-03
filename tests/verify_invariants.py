#!/usr/bin/env python3
"""Deterministic static and artifact invariant checks for Crimson Desert ASI plugins."""

from __future__ import annotations

import argparse
import configparser
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

MOD_SPECS = {
    "autoloot": {
        "src_dir": ROOT / "src" / "autoloot",
        "game_api": ROOT / "src" / "autoloot" / "game_api.cpp",
        "aob_script": ROOT / "tests" / "verify_binary_aobs.py",
        "binary": ROOT / "dist" / "NaxAutoLoot.asi",
        "ini": ROOT / "dist" / "NaxAutoLoot.ini",
        "hotkey_keys": {
            "HotkeyMenu",
            "HotkeyToggle",
            "HotkeyInstantSweep",
            "HotkeyCycleRange",
            "HotkeyDumpNearby",
            "HotkeySellNow",
        },
    },
    "loader": {
        "src_dir": ROOT / "src" / "loader",
        "game_api": None,
        "aob_script": None,
        "binary": ROOT / "dist" / "winmm.dll",
        "ini": None,
        "hotkey_keys": set(),
    },
}

RESERVED_SIBLING_HOTKEYS = {'F2': 'Nax-FastLoad', 'F3': 'Nax-HDRFix', 'F4': 'Nax-HDRFix', 'F5': 'Nax-QuestHelper', 'F6': 'Nax-QuestHelper', 'F12': 'Steam'}

FORBIDDEN_PATCH_TOKENS = (
    "VirtualProtect",
    "VirtualProtectEx",
    "NtProtectVirtualMemory",
    "ZwProtectVirtualMemory",
    "WriteProcessMemory",
    "MH_Initialize",
    "MH_CreateHook",
    "MinHook",
)

HEX_AOB_RE = re.compile(
    r"""["']((?:[0-9A-Fa-f]{2}|\?\?)(?:\s+(?:[0-9A-Fa-f]{2}|\?\?)){5,})["']"""
)


def strip_cpp_comments(text: str) -> str:
    """Remove C and C++ comments while keeping line structure intact."""
    out: list[str] = []
    i = 0
    n = len(text)
    in_str = False
    in_char = False
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_str:
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(nxt)
                i += 2
                continue
            if ch == '"':
                in_str = False
            i += 1
            continue
        if in_char:
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(nxt)
                i += 2
                continue
            if ch == "'":
                in_char = False
            i += 1
            continue
        if ch == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                i += 1
            continue
        if ch == "/" and nxt == "*":
            i += 2
            while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                if text[i] == "\n":
                    out.append("\n")
                i += 1
            i += 2
            continue
        if ch == '"':
            in_str = True
        elif ch == "'":
            in_char = True
        out.append(ch)
        i += 1
    return "".join(out)


def normalize_aob(pattern: str) -> str:
    return " ".join(pattern.upper().split())


def parse_pe_imports(data: bytes) -> list[str]:
    """Parse imported DLL names from a 64-bit or 32-bit PE image."""
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("Missing MZ header.")
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise ValueError("Missing PE signature.")
    num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic == 0x20B:
        data_dir_off = opt_off + 112
    elif magic == 0x10B:
        data_dir_off = opt_off + 96
    else:
        raise ValueError(f"Unsupported PE optional header magic: 0x{magic:x}.")

    import_rva, import_size = struct.unpack_from("<II", data, data_dir_off + 8)
    if import_rva == 0 or import_size == 0:
        return []

    sec_off = opt_off + opt_size
    sections: list[tuple[int, int, int, int]] = []
    for idx in range(num_sections):
        off = sec_off + idx * 40
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, off + 8)
        sections.append((vaddr, max(vsize, rsize), rptr, rsize))

    def rva_to_offset(rva: int) -> int | None:
        for vaddr, span, rptr, rsize in sections:
            if vaddr <= rva < vaddr + span:
                rel = rva - vaddr
                if rel < rsize:
                    return rptr + rel
        return None

    desc_off = rva_to_offset(import_rva)
    if desc_off is None:
        return []

    imports: list[str] = []
    while desc_off + 20 <= len(data):
        orig_first, stamp, fwd, name_rva, first_thunk = struct.unpack_from("<IIIII", data, desc_off)
        if orig_first == 0 and stamp == 0 and fwd == 0 and name_rva == 0 and first_thunk == 0:
            break
        name_off = rva_to_offset(name_rva)
        if name_off is not None:
            end = data.find(b"\x00", name_off)
            if end != -1:
                imports.append(data[name_off:end].decode("ascii", errors="replace").lower())
        desc_off += 20
    return imports


def check_no_forbidden_patch_apis(selected_mods: list[str]) -> tuple[bool, str]:
    token_re = re.compile(r"\b(" + "|".join(FORBIDDEN_PATCH_TOKENS) + r")\b")
    violations: list[str] = []
    for mod in selected_mods:
        src_dirs = [MOD_SPECS[mod]["src_dir"], *MOD_SPECS[mod].get("extra_src_dirs", [])]
        for src_dir in src_dirs:
            for path in sorted(src_dir.rglob("*")):
                if path.suffix.lower() not in {".cpp", ".h", ".hpp", ".c", ".asm"}:
                    continue
                cleaned = strip_cpp_comments(path.read_text(encoding="utf-8", errors="replace"))
                for lineno, line in enumerate(cleaned.splitlines(), 1):
                    for m in token_re.finditer(line):
                        violations.append(f"{path.relative_to(ROOT)}:{lineno} ({m.group(1)})")
    if violations:
        return False, "Forbidden memory-patching API references found: " + ", ".join(violations)
    return True, f"Checked all sources across {', '.join(selected_mods)} with zero forbidden patch APIs."


def check_aob_patterns_synced(selected_mods: list[str]) -> tuple[bool, str]:
    missing: list[str] = []
    checked = 0
    for mod in selected_mods:
        cpp_path = MOD_SPECS[mod]["game_api"]
        py_path = MOD_SPECS[mod]["aob_script"]
        if cpp_path is None or py_path is None:
            continue
        cpp_clean = strip_cpp_comments(cpp_path.read_text(encoding="utf-8", errors="replace"))
        py_text = py_path.read_text(encoding="utf-8", errors="replace")
        cpp_pats = {normalize_aob(m.group(1)) for m in HEX_AOB_RE.finditer(cpp_clean)}
        py_pats = {normalize_aob(m.group(1)) for m in HEX_AOB_RE.finditer(py_text)}
        checked += len(cpp_pats)
        for pat in sorted(cpp_pats - py_pats):
            missing.append(f"{mod}: '{pat[:36]}...' missing from {py_path.name}")
    if missing:
        return False, "; ".join(missing)
    return True, f"Verified {checked} C++ AOB patterns against their offline Python verifiers."


def check_default_hotkeys_disjoint() -> tuple[bool, str]:
    seen: dict[str, tuple[str, str]] = {}
    collisions: list[str] = []
    checked_mods: list[str] = []
    for mod, spec in MOD_SPECS.items():
        ini_path = spec["ini"]
        if ini_path is None or not ini_path.is_file():
            continue
        checked_mods.append(mod)
        cfg = configparser.ConfigParser(interpolation=None)
        cfg.optionxform = str
        cfg.read(ini_path, encoding="utf-8-sig")
        for section in cfg.sections():
            for key, val in cfg.items(section):
                if key not in spec["hotkey_keys"]:
                    continue
                norm_val = val.strip().upper()
                if not norm_val or norm_val in {"NONE", "0", "UNBOUND"}:
                    continue
                if norm_val in RESERVED_SIBLING_HOTKEYS:
                    collisions.append(f"{norm_val} in {mod}.{key} collides with sibling {RESERVED_SIBLING_HOTKEYS[norm_val]}")
                elif norm_val in seen:
                    prev_mod, prev_key = seen[norm_val]
                    collisions.append(f"{norm_val} bound in both {prev_mod}.{prev_key} and {mod}.{key}")
                else:
                    seen[norm_val] = (mod, key)
    if collisions:
        return False, "Default hotkey collisions detected: " + ", ".join(collisions)
    return True, f"Verified {len(seen)} default hotkeys across {', '.join(checked_mods)} with zero collisions."


def check_release_binaries_clean(selected_mods: list[str]) -> tuple[bool, str]:
    dynamic_crt = {"vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "ucrtbase.dll"}
    user_path_re = re.compile(rb"[A-Za-z]:\\Users\\[^\\\x00]{1,40}\\", re.IGNORECASE)
    user_path_u16_re = re.compile(
        rb"[A-Za-z]\x00:\x00\\\x00U\x00s\x00e\x00r\x00s\x00\\\x00", re.IGNORECASE
    )
    pdb_re = re.compile(rb"[A-Za-z]:\\[^\x00]{2,160}\.pdb\x00", re.IGNORECASE)
    issues: list[str] = []
    checked = 0
    for mod in selected_mods:
        bin_paths = [MOD_SPECS[mod]["binary"], *MOD_SPECS[mod].get("extra_binaries", [])]
        for bin_path in bin_paths:
            if not bin_path.is_file():
                issues.append(f"{bin_path.name} missing from dist/")
                continue
            data = bin_path.read_bytes()
            checked += 1
            try:
                imports = parse_pe_imports(data)
            except ValueError as exc:
                issues.append(f"{bin_path.name}: {exc}")
                continue
            bad_crt = sorted(set(imports) & dynamic_crt)
            if bad_crt:
                issues.append(f"{bin_path.name} imports dynamic CRT: {', '.join(bad_crt)}")
            if user_path_re.search(data) or user_path_u16_re.search(data):
                issues.append(f"{bin_path.name} contains an embedded user-profile path")
            if pdb_re.search(data):
                issues.append(f"{bin_path.name} contains an embedded PDB path")
    if issues:
        return False, "; ".join(issues)
    return True, f"Verified {checked} dist binaries use static CRT with zero PDB or user-path leaks."


def main() -> int:
    parser = argparse.ArgumentParser(description="Run deterministic static and binary invariant checks.")
    parser.add_argument(
        "--mod",
        choices=["all", *MOD_SPECS.keys()],
        default="all",
        help="Target mod scope to verify (default: all).",
    )
    args = parser.parse_args()
    selected = list(MOD_SPECS.keys()) if args.mod == "all" else [args.mod]

    tests = [
        ("verify_invariants.py::no_forbidden_memory_patch_apis_in_sources", lambda: check_no_forbidden_patch_apis(selected)),
        ("verify_invariants.py::all_cpp_aob_patterns_covered_by_offline_verifiers", lambda: check_aob_patterns_synced(selected)),
        ("verify_invariants.py::default_hotkeys_disjoint_across_all_mods", check_default_hotkeys_disjoint),
        ("verify_invariants.py::release_binaries_static_crt_and_no_debug_path_leaks", lambda: check_release_binaries_clean(selected)),
    ]

    failed = 0
    for name, fn in tests:
        ok, detail = fn()
        status = "PASS" if ok else "FAIL"
        print(f"[{status}] {name} - {detail}")
        if not ok:
            failed += 1

    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
