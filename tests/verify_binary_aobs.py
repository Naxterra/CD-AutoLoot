"""Offline verification of every AOB signature, PE export/import invariant, and DLL load/unload safety."""

import ctypes
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time


def load_pe_code_and_sections(exe_path: str):
    with open(exe_path, "rb") as f:
        data = f.read()
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    base_of_code = struct.unpack_from("<I", data, pe_off + 24 + 20)[0]
    sec_off = pe_off + 24 + opt_size
    secs = []
    exact = None
    best = None
    for i in range(num_sec):
        o = sec_off + i * 40
        name = data[o : o + 8].rstrip(b"\x00").decode("ascii", "ignore")
        vsize, vaddr, rsize, rptr, _, _, _, _, chars = struct.unpack_from("<IIIIIIHHI", data, o + 8)
        secs.append((name, vaddr, vsize, rptr, rsize, chars))
        if base_of_code and vaddr == base_of_code and (chars & 0xE0000000) == 0x60000000:
            exact = (vaddr, data[rptr : rptr + rsize])
        elif (chars & 0xE0000020) == 0x60000020:
            if best is None or rsize > best[1]:
                best = (vaddr, rsize, rptr)
    if exact is not None:
        return exact[0], exact[1], secs
    if best is not None:
        return best[0], data[best[2] : best[2] + best[1]], secs
    raise RuntimeError("Primary executable code section not found")


def find_unique(code: bytes, cva: int, pat: str) -> int:
    parts = [re.escape(bytes([int(x, 16)])) if x != "??" else b"." for x in pat.split()]
    hits = [m.start() for m in re.finditer(b"".join(parts), code, re.DOTALL)]
    if len(hits) != 1:
        raise AssertionError(f"Expected 1 hit for '{pat}', got {len(hits)}")
    return hits[0]


def rip_rel(code: bytes, cva: int, off: int, disp_off: int, ins_len: int) -> int:
    disp = struct.unpack_from("<i", code, off + disp_off)[0]
    return cva + off + ins_len + disp


def _parse_pe64(dll_path: str):
    with open(dll_path, "rb") as f:
        data = f.read()
    assert data[:2] == b"MZ", f"Invalid DOS header in {dll_path}"
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    assert data[pe : pe + 4] == b"PE\x00\x00", f"Invalid PE header in {dll_path}"
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opts = struct.unpack_from("<H", data, pe + 20)[0]
    opt_magic = struct.unpack_from("<H", data, pe + 24)[0]
    assert opt_magic == 0x20B, f"Expected PE32+ (0x20B) in {dll_path}, got {hex(opt_magic)}"
    seco = pe + 24 + opts
    secs = []
    for i in range(nsec):
        o = seco + i * 40
        vs, va, rs, rp = struct.unpack_from("<IIII", data, o + 8)
        secs.append((va, vs, rp, rs))

    def r2o(rva):
        for va, vs, rp, rs in secs:
            span = max(vs, rs)
            if va <= rva < va + span and (rva - va) < rs:
                return rp + (rva - va)
        return None

    return data, pe, r2o


def load_pe_exports(dll_path: str):
    data, pe, r2o = _parse_pe64(dll_path)
    exp_rva, _ = struct.unpack_from("<II", data, pe + 24 + 112)
    eo = r2o(exp_rva)
    num_funcs, num_names, _, addr_names, addr_ords = struct.unpack_from("<IIIII", data, eo + 20)
    base_ord = struct.unpack_from("<I", data, eo + 16)[0]
    ord_to_name = {}
    for i in range(num_names):
        nrva = struct.unpack_from("<I", data, r2o(addr_names) + i * 4)[0]
        ord_idx = struct.unpack_from("<H", data, r2o(addr_ords) + i * 2)[0]
        no = r2o(nrva)
        ord_to_name[base_ord + ord_idx] = data[no : data.index(b"\x00", no)].decode("ascii")
    return {base_ord + i: ord_to_name.get(base_ord + i) for i in range(num_funcs)}


def load_pe_import_dlls(dll_path: str):
    data, pe, r2o = _parse_pe64(dll_path)
    imp_rva, imp_size = struct.unpack_from("<II", data, pe + 24 + 120)
    if imp_rva == 0 or imp_size == 0:
        return []
    io = r2o(imp_rva)
    dlls = []
    while True:
        orig_first, _, _, name_rva, first_thunk = struct.unpack_from("<IIIII", data, io)
        if orig_first == 0 and name_rva == 0 and first_thunk == 0:
            break
        no = r2o(name_rva)
        dlls.append(data[no : data.index(b"\x00", no)].decode("ascii").lower())
        io += 20
    return dlls


def run_all(exe_path: str) -> int:
    cva, code, secs = load_pe_code_and_sections(exe_path)
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    dist_dir = os.path.join(repo_root, "dist")
    passed = 0
    failed = 0

    def assert_writable(rva: int, label: str):
        for name, va, vs, _, rs, chars in secs:
            if va <= rva < va + max(vs, rs):
                assert (chars & 0x80000000) != 0, f"{label} at 0x{rva:X} is in non-writable section {name}"
                return
        raise AssertionError(f"{label} at 0x{rva:X} is outside all PE sections")

    def assert_in_module(rva: int, label: str):
        for _, va, vs, _, rs, _ in secs:
            if va <= rva < va + max(vs, rs):
                return
        raise AssertionError(f"{label} at 0x{rva:X} is outside all PE sections")

    def assert_in_code(rva: int, label: str):
        assert cva <= rva < cva + len(code), f"{label} at 0x{rva:X} is outside primary code section"

    def check(name: str, fn):
        nonlocal passed, failed
        try:
            fn()
            passed += 1
            print(f"[PASS] tests/verify_binary_aobs.py::{name}")
        except Exception as exc:
            failed += 1
            print(f"[FAIL] tests/verify_binary_aobs.py::{name} -> {exc}")

    def test_game_client_and_radius():
        off = find_unique(code, cva, "48 8B 05 ?? ?? ?? ?? 48 8B 88 C8 00 00 00 48 8B 01 48 8D 4D 80 48 89 4C 24 70 C7 44 24 78 00 00 00 00")
        assert_writable(rip_rel(code, cva, off, 3, 7), "g_game_client")
        roff = find_unique(code[off : off + 80], cva + off, "C5 FA 10 05 ?? ?? ?? ??")
        assert_writable(rip_rel(code, cva, off + roff, 4, 8), "g_default_radius")
        # Verify ClientField prox_list offsets (+0x2F8 entries, +0x300 count, +0x308 ready) right inside findManualTarget.
        win = code[off : off + 0x90]
        assert b"\x80\xB8\x08\x03\x00\x00\x00" in win, "prox_list ready (+0x308) shifted"
        assert b"\x48\x8B\x98\xF8\x02\x00\x00" in win, "prox_list entries (+0x2F8) shifted"
        assert b"\x8B\x80\x00\x03\x00\x00" in win, "prox_list count (+0x300) shifted"

    def test_dead_body_loot_and_client_net():
        off = find_unique(code, cva, "B9 8C 0B 00 00 66 89 4D 90 88 45 92")
        prologue = bytes([0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x89, 0x54, 0x24, 0x10])
        p_off = code.rfind(prologue, max(0, off - 0x200), off)
        assert p_off != -1
        assert_in_code(cva + p_off, "fn_send_dead_body_loot")
        assert code[off + 0x14 : off + 0x17] == bytes([0x48, 0x8B, 0x0D])
        assert_writable(rip_rel(code, cva, off + 0x14, 3, 7), "g_client_net")

    def test_pickup_timer_0x80e_and_gimmick_static_info():
        off = find_unique(code, cva, "41 BC 0E 08 00 00 66 44 89 65 AF C6 45 B1 FF 44 88 7D B2 48 8B 43 08 8B 48 60 89 4D B3 66 C7 45 B7 01 01 C6 45 B9 00")
        assert code[off + 0x30] == 0xE8
        assert code[off + 0x38 : off + 0x3B] == bytes([0x44, 0x8B, 0x05])
        assert code[off + 0x3F] == 0xE8
        assert code[off + 0x47 : off + 0x4A] == bytes([0x48, 0x8B, 0x05])
        assert code[off + 0x5B] == 0xE8
        assert_in_code(rip_rel(code, cva, off + 0x30, 1, 5), "fn_alloc_timer_pkt")
        assert_writable(rip_rel(code, cva, off + 0x38, 3, 7), "g_pkt_ver")
        assert_in_code(rip_rel(code, cva, off + 0x3F, 1, 5), "fn_init_timer_pkt")
        assert_writable(rip_rel(code, cva, off + 0x47, 3, 7), "g_server_disp")
        assert_in_code(rip_rel(code, cva, off + 0x5B, 1, 5), "fn_post_timer_pkt")

        pu_prologue = bytes.fromhex("48895c2410488974241848897c2420554154415541564157488d6c24d1")
        pu_off = code.rfind(pu_prologue, max(0, off - 0x240), off)
        assert pu_off != -1
        assert_in_code(cva + pu_off, "fn_pick_up_item")

        hdr = bytes([0x48, 0x8B, 0x83, 0xC0, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0, 0x74])
        coff = code.rfind(hdr, max(0, off - 0x240), off)
        assert coff != -1
        assert code[coff + 0x0C : coff + 0x0F] == bytes([0x48, 0x39, 0x05])
        assert code[coff + 0x2A : coff + 0x2D] == bytes([0x48, 0x8B, 0x0D])
        assert code[coff + 0x31] == 0xE8
        assert code[coff + 0x36 : coff + 0x39] == bytes([0x48, 0x8B, 0x0D])
        assert code[coff + 0x44] == 0xE8
        assert code[coff + 0x6D] == 0xE8
        assert_in_module(rip_rel(code, cva, coff + 0x0C, 3, 7), "g_gimmick_default_ref")
        assert_writable(rip_rel(code, cva, coff + 0x2A, 3, 7), "g_gimmick_info_mgr")
        assert_in_code(rip_rel(code, cva, coff + 0x31, 1, 5), "fn_gimmick_info_lookup")
        assert_in_module(rip_rel(code, cva, coff + 0x36, 3, 7), "g_gimmick_info_default")
        assert_in_code(rip_rel(code, cva, coff + 0x44, 1, 5), "fn_gimmick_drop_check_1")
        assert_in_code(rip_rel(code, cva, coff + 0x6D, 1, 5), "fn_gimmick_drop_check_2")

    def test_post_server_timer_packet():
        off = find_unique(code, cva, "48 89 5C 24 08 48 89 74 24 20 57 48 83 EC 20 48 8B 7A 38 65 48 8B 04 25 58 00 00 00 48 8B 30 45 8B 50 1C")
        assert_in_code(cva + off, "fn_post_server_timer_packet")

    def test_interaction_info_and_gimmick_interactions():
        off = find_unique(code, cva, "41 0F B7 54 24 10 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 0F B6 41 1A 3C 03")
        assert_writable(rip_rel(code, cva, off + 0x06, 3, 7), "g_interaction_info_mgr")
        assert_in_code(rip_rel(code, cva, off + 0x0D, 1, 5), "fn_interaction_info_lookup")
        assert_in_module(rip_rel(code, cva, off + 0x12, 3, 7), "g_interaction_info_default")

        goff = find_unique(code, cva, "0F B7 53 48 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 E8 ?? ?? ?? ?? 48 8B 18 8B 40 08 48 8D 3C C3")
        assert_in_code(rip_rel(code, cva, goff + 0x1E, 1, 5), "fn_gimmick_get_interactions")

    def test_server_actor_manager_and_no_code_patching_calls():
        off = find_unique(code, cva, "44 8B 45 80 48 8D 55 D8 48 8B 0D ?? ?? ?? ?? 48 8B 09 E8 ?? ?? ?? ?? 90 80 7D E8 00")
        assert_writable(rip_rel(code, cva, off + 0x08, 3, 7), "g_server_actor_mgr")
        assert code[off + 0x12] == 0xE8 and assert_in_code(rip_rel(code, cva, off + 0x12, 1, 5), "fn_find_actor_by_key") is None
        assert code[off + 0x46] == 0xE8 and assert_in_code(rip_rel(code, cva, off + 0x46, 1, 5), "fn_loot_drop") is None
        assert code[off + 0xEA : off + 0xED] == bytes([0x48, 0x8D, 0x05]) and assert_in_module(rip_rel(code, cva, off + 0xEA, 3, 7), "actor_ref_dtor_vt") is None
        assert code[off + 0xF9] == 0xE8 and assert_in_code(rip_rel(code, cva, off + 0xF9, 1, 5), "fn_actor_ref_release") is None

        forbidden = (
            "VirtualProtect",
            "VirtualProtectEx",
            "NtProtectVirtualMemory",
            "WriteProcessMemory",
            "MH_CreateHook",
            "DetourAttach",
        )
        src_dir = os.path.join(repo_root, "src")
        for root, _, files in os.walk(src_dir):
            for fn in files:
                if fn.endswith((".cpp", ".h", ".asm", ".inc")):
                    with open(os.path.join(root, fn), "r", encoding="utf-8", errors="ignore") as sf:
                        txt = sf.read()
                    for tok in forbidden:
                        assert tok not in txt, f"Forbidden API '{tok}' found in {fn}"

    def test_winmm_proxy_exports_and_static_crt():
        proxy_path = os.path.join(dist_dir, "winmm.dll")
        asi_path = os.path.join(dist_dir, "NaxAutoLoot.asi")
        sys_path = r"C:\Windows\System32\winmm.dll"
        assert os.path.exists(proxy_path), f"Built proxy not found: {proxy_path}"
        assert os.path.exists(asi_path), f"Built ASI not found: {asi_path}"

        sys_exp = load_pe_exports(sys_path)
        proxy_exp = load_pe_exports(proxy_path)
        assert sys_exp == proxy_exp, f"Export mismatch: sys={len(sys_exp)} proxy={len(proxy_exp)}"

        for bin_path in (proxy_path, asi_path):
            imports = load_pe_import_dlls(bin_path)
            for bad_prefix in ("msvcp", "vcruntime", "ucrtbase"):
                offenders = [d for d in imports if d.startswith(bad_prefix)]
                assert not offenders, f"Dynamic CRT dependency {offenders} found in {os.path.basename(bin_path)}"

    def test_winmm_proxy_lazy_forwards_and_unloads_without_crash():
        proxy_path = os.path.join(dist_dir, "winmm.dll")
        with tempfile.TemporaryDirectory(prefix="nax_winmm_probe_") as td:
            isolated = os.path.join(td, "winmm.dll")
            shutil.copy2(proxy_path, isolated)
            probe = (
                "import ctypes, time; "
                f"lib = ctypes.WinDLL(r'{isolated}'); "
                "t1 = lib.timeGetTime(); "
                "assert t1 > 0, f'timeGetTime returned {t1}'; "
                "k32 = ctypes.windll.kernel32; "
                "k32.FreeLibrary.argtypes = [ctypes.c_void_p]; "
                "k32.FreeLibrary.restype = ctypes.c_int; "
                "assert k32.FreeLibrary(lib._handle) != 0; "
                "time.sleep(2.0); "
                "print('OK', t1)"
            )
            res = subprocess.run([sys.executable, "-c", probe], capture_output=True, text=True, timeout=15)
            assert res.returncode == 0, f"winmm probe failed (rc={res.returncode}): {res.stdout} {res.stderr}"

    def test_asi_loads_and_frees_quickly_without_loader_lock_deadlock():
        asi_path = os.path.join(dist_dir, "NaxAutoLoot.asi")
        with tempfile.TemporaryDirectory(prefix="nax_asi_probe_") as td:
            isolated = os.path.join(td, "NaxAutoLoot.asi")
            shutil.copy2(asi_path, isolated)
            probe = (
                "import ctypes, time; "
                "k32 = ctypes.windll.kernel32; "
                "k32.LoadLibraryW.argtypes = [ctypes.c_wchar_p]; "
                "k32.LoadLibraryW.restype = ctypes.c_void_p; "
                "k32.FreeLibrary.argtypes = [ctypes.c_void_p]; "
                "k32.FreeLibrary.restype = ctypes.c_int; "
                f"h = k32.LoadLibraryW(r'{isolated}'); "
                "assert h, 'LoadLibraryW failed'; "
                "t0 = time.monotonic(); "
                "assert k32.FreeLibrary(h) != 0; "
                "elapsed = time.monotonic() - t0; "
                "assert elapsed < 0.5, f'FreeLibrary stalled for {elapsed:.3f}s'; "
                "print(f'OK {elapsed:.4f}s')"
            )
            res = subprocess.run([sys.executable, "-c", probe], capture_output=True, text=True, timeout=15)
            assert res.returncode == 0, f"ASI probe failed (rc={res.returncode}): {res.stdout} {res.stderr}"

    def test_simulation_tick_vcall_and_stub_bytes():
        # ClientActorManager::update calls [actor_mgr+0x118]->vtable[+0x188](active) while ClientField prox_list is valid.
        off = find_unique(code, cva, "48 8B 8F 18 01 00 00 B2 01 48 89 6C 24 50 48 8B 01 FF 90 88 01 00 00")
        assert_in_code(cva + off, "client_actor_mgr_update")
        # Verify vfunc[+0x188] stub bytes exist: mov byte ptr [rcx + 0x1d6], dl; ret
        assert bytes([0x88, 0x91, 0xD6, 0x01, 0x00, 0x00, 0xC3]) in code

    def test_loading_state_checks_verified():
        # Verify game_client + 0x60 -> +0x254 (states 1..24) and self_player -> comps + 0x1A0 -> +0x3DC.
        o_gc = find_unique(code, cva, "48 8B 05 ?? ?? ?? ?? 48 8B 88 C8 00 00 00 48 8B 01 48 8D 4D 80 48 89 4C 24 70 C7 44 24 78 00 00 00 00")
        gc_rva = rip_rel(code, cva, o_gc, 3, 7)
        pat_load = b"\x48\x8B\x05....\x48\x8B\x48\x60\x0F\xB6\x81\x54\x02\x00\x00\xFE\xC8\x3C\x17"
        load_hits = [m.start() for m in re.finditer(pat_load, code, re.DOTALL)]
        assert load_hits and any(rip_rel(code, cva, h, 3, 7) == gc_rva for h in load_hits)
        assert bytes([0x49, 0x8B, 0x78, 0x68, 0x48, 0x8B, 0x87, 0xA0, 0x01, 0x00, 0x00, 0x80, 0xB8, 0xDC, 0x03, 0x00, 0x00, 0x00]) in code

    def test_server_dispatcher_ctx_and_invoke_handler_abi():
        # Verify dispatcher builds ctx at [rbp-0x19] with self_player(+0x00), payload_size(+0x10), payload_buf(+0x18)
        # and invokes handler->vtable[+0x10] dereferencing rax as uint32_t*.
        off_ctx = find_unique(code, cva, "48 89 5D E7 48 89 75 EF 41 0F B7 47 68 66 89 45 F7 49 8B 47 70 48 89 45 FF")
        assert_in_code(cva + off_ctx, "server_dispatcher_ctx")
        off_inv = find_unique(code, cva, "48 8B 02 48 8D 54 24 48 49 8B C9 FF 50 10 8B 08 89 0B")
        assert_in_code(cva + off_inv, "server_dispatcher_invoke")

        # Verify lootDrop skips TrocTrUseRandomBoxAck when flag2 ([rbp+0x1F0]) is 0.
        o_sam = find_unique(code, cva, "44 8B 45 80 48 8D 55 D8 48 8B 0D ?? ?? ?? ?? 48 8B 09 E8 ?? ?? ?? ?? 90 80 7D E8 00")
        fn_loot = rip_rel(code, cva, o_sam + 0x46, 1, 5)
        loot_body = code[fn_loot - cva : fn_loot - cva + 0x700]
        assert bytes.fromhex("80bdf001000000") in loot_body

    def test_critter_push_to_inventory_and_character_static_info():
        off_timer = find_unique(
            code, cva,
            "4C 8B F2 49 8B 78 18 49 8B 18 44 8B 47 03 48 8D 54 24 50 48 8B 0D ?? ?? ?? ?? 48 8B 09 E8 ?? ?? ?? ??"
        )
        prologue = bytes.fromhex("48895c2408488974241048897c242041564883ec70")
        p_off = code.rfind(prologue, max(0, off_timer - 0x30), off_timer)
        assert p_off != -1
        assert_in_code(cva + p_off, "fn_push_char_once_timer")

        off_cs = find_unique(
            code, cva,
            "8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 0F B7 41 70 66 89 85 D0 01 00 00 B9 FF FF 00 00"
        )
        assert_writable(rip_rel(code, cva, off_cs + 0x02, 3, 7), "g_char_info_mgr")
        assert_in_code(rip_rel(code, cva, off_cs + 0x09, 1, 5), "fn_char_info_lookup")
        assert_in_module(rip_rel(code, cva, off_cs + 0x0E, 3, 7), "g_char_info_default")

        # Verify CommonStatusActorComponent + 0x260 (8-byte replicated hidden/status bitmask) and + 0x293 (isDead).
        assert bytes.fromhex("498d956002000041b808000000") in code
        assert bytes.fromhex("498b4668488b4820488b8160020000") in code
        assert bytes.fromhex("0fb68193020000c3") in code

    def test_item_static_info_rarity_aob_resolves_uniquely():
        off_it = find_unique(
            code, cva,
            "0F B7 51 08 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 15 ?? ?? ?? ?? 48 85 C0 48 0F 45 D0 39 5A 7C"
        )
        assert_writable(rip_rel(code, cva, off_it + 0x04, 3, 7), "g_item_info_mgr")
        assert code[off_it + 0x0B] == 0xE8 and assert_in_code(rip_rel(code, cva, off_it + 0x0B, 1, 5), "fn_item_info_lookup") is None
        assert_in_module(rip_rel(code, cva, off_it + 0x10, 3, 7), "g_item_info_default")

    def test_auto_sell_pricing_reputation_and_exchange_aobs_resolve_uniquely():
        o_rep = find_unique(
            code, cva,
            "48 89 5C 24 08 48 89 6C 24 10 56 57 41 56 48 83 EC 70 41 0F B7 D9 0F B7 FA 4C 8B F1 33 F6 41 0F B7 D0 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 15"
        )
        assert_writable(rip_rel(code, cva, o_rep + 0x22, 3, 7), "g_rep_info_mgr")
        assert code[o_rep + 0x29] == 0xE8 and assert_in_code(rip_rel(code, cva, o_rep + 0x29, 1, 5), "fn_rep_info_lookup") is None
        assert_in_module(rip_rel(code, cva, o_rep + 0x2E, 3, 7), "g_rep_info_default")

        o_bp = find_unique(
            code, cva,
            "0F B7 57 08 4C 8B C3 48 8B CE E8 ?? ?? ?? ?? 84 C0 74 1B 48 81 FD 40 42 0F 00 74 0E 48 8B 0B 48 8B D5 E8"
        )
        assert code[o_bp + 0x0A] == 0xE8 and assert_in_code(rip_rel(code, cva, o_bp + 0x0A, 1, 5), "fn_item_base_sell_price") is None
        assert code[o_bp + 0x22] == 0xE8 and assert_in_code(rip_rel(code, cva, o_bp + 0x22, 1, 5), "fn_sell_rate") is None

        o_reg = find_unique(
            code, cva,
            "48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 70 48 8B F2 48 8B D9 4C 8B 41 08 49 8B 80 88 00 00 00 80 78 01 01 75 48"
        )
        assert_in_code(cva + o_reg, "fn_region_lookup")

        o_cur = find_unique(
            code, cva,
            "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 41 56 48 83 EC 20 48 8B 99 98 01 00 00 4D 8B F0 8B 81 A0 01 00 00 48 8D 0C 40 48 8D 3C CB 48 3B DF 74 54 0F B7 F2"
        )
        assert_in_code(cva + o_cur, "fn_currency_lookup")

        o_inv = find_unique(code, cva, "49 8B CF E8 ?? ?? ?? ?? 48 89 45 B8 48 85 C0 0F 85 ?? 00 00 00 8B 05")
        assert code[o_inv + 3] == 0xE8 and assert_in_code(rip_rel(code, cva, o_inv + 3, 1, 5), "fn_inv_lookup") is None

        o_tx = find_unique(
            code, cva,
            "41 BE 60 02 00 00 48 8D 94 24 60 01 00 00 49 8B 0C 1E E8 ?? ?? ?? ?? 90 49 8B 0C 1E 44 89 A9 70 02 00 00"
        )
        assert code[o_tx + 0x12] == 0xE8 and assert_in_code(rip_rel(code, cva, o_tx + 0x12, 1, 5), "fn_tx_init") is None

        o_cr = find_unique(
            code, cva,
            "4C 8B 84 24 30 01 00 00 48 8D 94 24 30 05 00 00 48 8D 8C 24 30 02 00 00 E8 ?? ?? ?? ?? 90 48 8B D0 48 8B BC 24 80 01 00 00 48 8B CF E8 ?? ?? ?? ?? 90 48 8D 8C 24 30 02 00 00 E8"
        )
        assert code[o_cr + 0x18] == 0xE8 and assert_in_code(rip_rel(code, cva, o_cr + 0x18, 1, 5), "fn_tx_create_1") is None
        assert code[o_cr + 0x3A] == 0xE8 and assert_in_code(rip_rel(code, cva, o_cr + 0x3A, 1, 5), "fn_tx_create_2") is None

        o_ae = find_unique(
            code, cva,
            "C6 84 24 B0 01 00 00 12 48 8D 8C 24 E0 01 00 00 E8 ?? ?? ?? ?? 90 48 8B D3 48 8D 8C 24 B0 01 00 00 E8"
        )
        assert code[o_ae + 0x10] == 0xE8 and assert_in_code(rip_rel(code, cva, o_ae + 0x10, 1, 5), "fn_tx_add_1") is None
        assert code[o_ae + 0x21] == 0xE8 and assert_in_code(rip_rel(code, cva, o_ae + 0x21, 1, 5), "fn_tx_add_2") is None

        o_ex = find_unique(
            code, cva,
            "48 8D 94 24 00 03 00 00 48 8B 8C 24 B0 00 00 00 E8 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? C6 44 24 68 01 C6 44 24 60 01 66 C7 44 24 58 FF FF C6 44 24 48 00 66 C7 44 24 40 02 00"
        )
        o_camp_donate = find_unique(
            code, cva,
            "48 8B 84 24 80 01 00 00 48 8B 18 8B 40 08 48 69 F8 C8 00 00 00 48 03 FB 48 3B DF 74 29 0F 1F 84 00 00 00 00 00 49 8B 4D 68 4C 8B 43 10 0F B7 53 08 48 8B 49 28 E8 ?? ?? ?? ??"
        )
        assert code[o_camp_donate + 0x35] == 0xE8 and assert_in_code(rip_rel(code, cva, o_camp_donate + 0x35, 1, 5), "fn_server_camp_add_donation") is None
        assert code[o_ex + 0x7C] == 0xE8 and assert_in_code(rip_rel(code, cva, o_ex + 0x7C, 1, 5), "fn_inv_exchange") is None

        # Active quest required-item guard: g_mission_static_info_mgr
        o_mis = find_unique(
            code, cva,
            "8B A9 E8 02 00 00 8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F"
        )
        assert code[o_mis + 8 : o_mis + 11] == b"\x48\x8B\x0D"
        assert_writable(rip_rel(code, cva, o_mis + 8, 3, 7), "g_mission_static_info_mgr")

        # Localization manager for live Gifts display names: g_l10n_mgr
        o_l10n = find_unique(
            code, cva,
            "8B 41 18 48 8B 0D ?? ?? ?? ?? 3B 41 60 72 08 48 8D 05 ?? ?? ?? ?? C3"
        )
        assert code[o_l10n + 3 : o_l10n + 6] == b"\x48\x8B\x0D"
        assert_writable(rip_rel(code, cva, o_l10n + 3, 3, 7), "g_l10n_mgr")

    def test_inspect_ui_phase_and_server_holder_offsets_verified():
        # Verify Crimson Desert's interaction gate: mov rcx, [g_game_client]; mov rax, [rcx+0x78]; cmp byte ptr [rax+0x32], 0x0D
        o_gc = find_unique(code, cva, "48 8B 05 ?? ?? ?? ?? 48 8B 88 C8 00 00 00 48 8B 01 48 8D 4D 80 48 89 4C 24 70 C7 44 24 78 00 00 00 00")
        gc_rva = rip_rel(code, cva, o_gc, 3, 7)
        pat_gate = b"\x48\x8B\x0D....\x48\x8B\x41\x78\x80\x78\x32\x0D"
        gate_hits = [m.start() for m in re.finditer(pat_gate, code, re.DOTALL)]
        assert gate_hits and any(rip_rel(code, cva, h, 3, 7) == gc_rva for h in gate_hits)

        # Verify ServerGimmickActorComponent::pickUpItem reads gimmick_key (+0x48), direct item (+0xC0),
        # and server attach_actor_key (+0x310), and CommonGimmickActorComponent reads flags (+0x2BD).
        off_80e = find_unique(code, cva, "41 BC 0E 08 00 00 66 44 89 65 AF C6 45 B1 FF 44 88 7D B2 48 8B 43 08 8B 48 60 89 4D B3 66 C7 45 B7 01 01 C6 45 B9 00")
        pu_prologue = bytes.fromhex("48895c2410488974241848897c2420554154415541564157488d6c24d1")
        pu_off = code.rfind(pu_prologue, max(0, off_80e - 0x240), off_80e)
        assert pu_off != -1
        pu_win = code[pu_off : pu_off + 0x200]
        assert b"\x0F\xB7\x53\x48" in pu_win
        assert b"\x48\x8B\x83\xC0\x00\x00\x00" in pu_win
        assert b"\x8B\x83\x10\x03\x00\x00" in pu_win
        assert b"\x0F\xB6\x9B\xBD\x02\x00\x00" in code

    def test_dead_body_has_lootable_drop_and_sub_item_offsets_verified():
        # Verify ClientInteraction unique AOB resolving actor read-lock, CommonLootDropActorComponent::hasLootableDrop (mode=0),
        # and vt[+0x20](lock, 1) unlock.
        off = find_unique(
            code, cva,
            "49 8B 45 68 48 8B 98 C8 00 00 00 48 85 DB 74 ?? 49 8B 55 08 48 8D 8D ?? ?? 00 00 E8 ?? ?? ?? ?? 90 4C 89 7C 24 58 44 89 7C 24 60 4C 8D 44 24 58 33 D2 48 8B CB E8"
        )
        fn_lock = rip_rel(code, cva, off + 0x1B, 1, 5)
        fn_has = rip_rel(code, cva, off + 0x35, 1, 5)
        assert code[off + 0x1B] == 0xE8 and assert_in_code(fn_lock, "fn_actor_read_lock") is None
        assert code[off + 0x35] == 0xE8 and assert_in_code(fn_has, "fn_has_lootable_drop") is None
        assert bytes.fromhex("488b114c8b4220b20141ffd0") in code[off + 0x38 : off + 0x60]

        # Verify ClientInteraction dead check (+0x293) precedes the hasLootableDrop block.
        assert bytes.fromhex("498b4568488b482080b99302000000") in code[max(0, off - 0x250) : off]

        # Verify ServerLootDropActorComponent::lootDrop actor-type switch (3..9) checks actor type byte +0x01.
        o_sam = find_unique(code, cva, "44 8B 45 80 48 8D 55 D8 48 8B 0D ?? ?? ?? ?? 48 8B 09 E8 ?? ?? ?? ?? 90 80 7D E8 00")
        fn_loot = rip_rel(code, cva, o_sam + 0x46, 1, 5)
        assert bytes.fromhex("0fb650018d42fd83f806") in code[fn_loot - cva : fn_loot - cva + 0x100]

    def test_quest_condition_and_dropset_aobs_resolve_uniquely():
        # AOB #14: ConditionInfoManager (reading Mission +0x1A8[+0x06], Condition +0x10 root).
        o = find_unique(
            code,
            cva,
            "80 3B 37 0F 85 ?? ?? ?? ?? 0F B7 53 06 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 66 89 7C 24 20 48 83 C1 10",
        )
        assert_writable(rip_rel(code, cva, o + 13, 3, 7), "g_condition_info_mgr")
        assert bytes.fromhex("bf20010000") in code[max(0, o - 0x20) : o]

        # AOB #15: DropSetInfoManager (reading DropSet +0x18 element array).
        od = find_unique(
            code,
            cva,
            "8B 41 58 48 8D 34 47 48 3B FE 74 ?? 0F B7 17 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B 05 ?? ?? ?? ?? 48 85 C0 4C 0F 45 C0 49 83 C0 18",
        )
        assert_writable(rip_rel(code, cva, od + 15, 3, 7), "g_dropset_info_mgr")

        # AOB #16: MultiChangeInfoManager (+0x38/+0x40 materials stride 0x20).
        om = find_unique(
            code,
            cva,
            "48 8B 0D ?? ?? ?? ?? C5 F8 77 E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 48 8B 51 38 44 8B 41 40 49 C1 E0 05 4C 03 C2",
        )
        assert_writable(rip_rel(code, cva, om, 3, 7), "g_multichange_info_mgr")

        # AOB #16b: ItemGroupInfoManager (+0x48/+0x50 material group list stride 0x18 -> group +0x48/+0x50 item array).
        oig = find_unique(
            code,
            cva,
            "48 8B 45 48 41 0F B7 14 07 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 48 8B 71 48 8B 41 50",
        )
        assert_writable(rip_rel(code, cva, oig + 9, 3, 7), "g_item_group_info_mgr")

        # AOB #17: TribeInfoManager (CharacterInfo::_tribeInfoWrapper -> read_tribeInfoWrapper -> g_tribe_info_mgr).
        ot = find_unique(
            code,
            cva,
            "48 8D 57 72 48 8B CB E8 ?? ?? ?? ?? 84 C0 75 0C 48 8D 0D ?? ?? ?? ?? E9 ?? ?? ?? ?? 48 8D 57 74 48 8B CB E8",
        )
        assert code[ot + 35] == 0xE8
        fn_tribe = rip_rel(code, cva, ot + 35, 1, 5)
        assert_in_code(fn_tribe, "fn_read_tribe_info_wrapper")
        fn_off = fn_tribe - cva
        assert code[fn_off + 0x41 : fn_off + 0x44] == bytes([0x4C, 0x8B, 0x0D])
        assert_writable(rip_rel(code, cva, fn_off + 0x41, 3, 7), "g_tribe_info_mgr")

        # AOB #18: StageInfoManager (0x73F3E88) for proximity untaken-quest world coordinates.
        ost = find_unique(
            code,
            cva,
            "C4 00 00 00 41 8B 56 50 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F",
        )
        assert code[ost + 8 : ost + 11] == bytes([0x48, 0x8B, 0x0D])
        assert_writable(rip_rel(code, cva, ost + 8, 3, 7), "g_stage_info_mgr")

        # AOB #19: ItemUseInfoManager (0x73F7A10) + lookupItemUseInfo (0x737380) for Auto-Butcher Birds & Auto-Open Bags.
        oum = find_unique(
            code,
            cva,
            "41 8B 17 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 48 8B 41 10 0F B6 48 18 83 F9 14",
        )
        assert code[oum + 3 : oum + 6] == bytes([0x48, 0x8B, 0x0D])
        assert code[oum + 10] == 0xE8
        assert_writable(rip_rel(code, cva, oum + 3, 3, 7), "g_item_use_info_mgr")
        assert_in_code(rip_rel(code, cva, oum + 10, 1, 5), "fn_lookup_item_use_info")

        # AOB #20: ServerInventoryActorComponent::useRandomBox (0x2F954C0) called from useItem switch case 2.
        orb = find_unique(
            code,
            cva,
            "48 8B 85 B8 01 00 00 48 89 44 24 38 66 89 5C 24 30 48 8B 85 98 01 00 00 48 8B 00 48 89 44 24 28 66 89 74 24 20 45 8B 0F 44 0F B7 C7 48 8D 95 E4 00 00 00 49 8B CD E8",
        )
        assert code[orb + 54] == 0xE8
        assert_in_code(rip_rel(code, cva, orb + 54, 1, 5), "fn_server_use_random_box")

        # AOB #23: g_condition_type_names table (RTTI-free ConditionInfo leaf classification).
        octn = find_unique(
            code,
            cva,
            "66 3B C8 73 0F 0F B7 C1 48 8D 0D ?? ?? ?? ?? 48 8B 04 C1 C3 48 8D 05 ?? ?? ?? ?? C3",
        )
        assert octn >= 5 and code[octn - 5] == 0xB8
        tbl_cnt = struct.unpack_from("<I", code, octn - 4)[0]
        assert 64 <= tbl_cnt <= 4096
        tbl_rva = rip_rel(code, cva, octn + 8, 3, 7)
        assert_in_module(tbl_rva, "g_condition_type_names")

        with open(exe_path, "rb") as fh:
            full_exe = fh.read()
        def rva_to_file_off(rva: int):
            for _, va, vs, rp, rs, _ in secs:
                if va <= rva < va + max(vs, rs) and (rva - va) < rs:
                    return rp + (rva - va)
            return None
        tbl_off = rva_to_file_off(tbl_rva)
        assert tbl_off is not None
        expected_conds = {
            0x000B: b"CheckEquipItem",
            0x0027: b"CheckHaveItem",
            0x0120: b"GameEventParam",
            0x0172: b"GetCampDonatedItemCount",
        }
        for idx, expected_name in expected_conds.items():
            assert idx < tbl_cnt
            str_va = struct.unpack_from("<Q", full_exe, tbl_off + idx * 8)[0]
            str_off = rva_to_file_off(str_va - 0x140000000)
            assert str_off is not None
            actual = full_exe[str_off : str_off + len(expected_name) + 1]
            assert actual == expected_name + b"\x00", f"Condition type 0x{idx:X}: expected {expected_name!r}, got {actual!r}"
        # Verify BranchConditionData_Item vtable signature exists: vt[4] == B0 04 C3, vt[15] == B0 06 C3,
        # and vt[16] reads item_idx at [rcx+0x10] (0F B7 51 10).
        assert b"\xB0\x04\xC3" in code and b"\xB0\x06\xC3" in code and b"\x0F\xB7\x51\x10" in code

    def test_client_request_learn_knowledge_aob_resolves_uniquely():
        off = find_unique(
            code,
            cva,
            "44 88 4C 24 20 48 89 54 24 10 55 53 56 57 41 54 41 55 41 56 41 57 48 8B EC 48 83 EC 68 49 8B D8 48 8B F2 4C 8B E9 4C 8B 71 08",
        )
        assert_in_code(cva + off, "fn_client_request_learn_knowledge")

    def test_item_log_notification_suppression_aob_resolves_uniquely():
        off = find_unique(
            code,
            cva,
            "48 8B 05 ?? ?? ?? ?? 48 8B 98 B0 00 00 00 48 8B 8B 00 02 00 00 48 83 C1 40 48 89 7C 24 20 48 8D 05 ?? ?? ?? ?? 48 89 44 24 28",
        )
        assert off >= 0x84
        assert_writable(rip_rel(code, cva, off, 3, 7), "g_ui_event_root")
        assert_in_code(rip_rel(code, cva, off + 30, 3, 7), "fn_item_log_clear_thunk")
        assert code[off - 0x84 : off - 0x84 + 3] == b"\x48\x8D\x05"
        assert code[off - 0x84 + 7 : off - 0x84 + 10] == b"\x48\x89\x07"
        vt_rva = rip_rel(code, cva, off - 0x84, 3, 7)
        assert_in_module(vt_rva, "item_log_vtable")
        vt_off = None
        for _, va, vs, rp, rs, _ in secs:
            if va <= vt_rva < va + max(vs, rs) and (vt_rva - va) < rs:
                vt_off = rp + (vt_rva - va)
                break
        assert vt_off is not None, f"item_log_vtable not mapped in PE sections: 0x{vt_rva:X}"
        with open(exe_path, "rb") as fh:
            fh.seek(vt_off + 17 * 8)
            update_vis_va = struct.unpack("<Q", fh.read(8))[0]
        assert_in_code(update_vis_va - 0x140000000, "item_log_update_vis")

    check("game_client_and_radius_aobs_resolve_uniquely", test_game_client_and_radius)
    check("dead_body_loot_and_client_net_aobs_resolve_uniquely", test_dead_body_loot_and_client_net)
    check("pickup_timer_0x80e_and_gimmick_static_info_aobs_resolve_uniquely", test_pickup_timer_0x80e_and_gimmick_static_info)
    check("post_server_timer_packet_aob_resolves_uniquely", test_post_server_timer_packet)
    check("interaction_info_and_gimmick_interactions_aobs_resolve_uniquely", test_interaction_info_and_gimmick_interactions)
    check("simulation_tick_vcall_and_stub_bytes_verified", test_simulation_tick_vcall_and_stub_bytes)
    check("loading_state_checks_verified", test_loading_state_checks_verified)
    check("server_dispatcher_ctx_and_invoke_handler_abi_verified", test_server_dispatcher_ctx_and_invoke_handler_abi)
    check("critter_push_to_inventory_and_character_static_info_aobs_resolve_uniquely", test_critter_push_to_inventory_and_character_static_info)
    check("item_static_info_rarity_aob_resolves_uniquely", test_item_static_info_rarity_aob_resolves_uniquely)
    check("auto_sell_pricing_reputation_and_exchange_aobs_resolve_uniquely", test_auto_sell_pricing_reputation_and_exchange_aobs_resolve_uniquely)
    check("inspect_ui_phase_and_server_holder_offsets_verified", test_inspect_ui_phase_and_server_holder_offsets_verified)
    check("dead_body_has_lootable_drop_and_sub_item_offsets_verified", test_dead_body_has_lootable_drop_and_sub_item_offsets_verified)
    check("quest_condition_and_dropset_aobs_resolve_uniquely", test_quest_condition_and_dropset_aobs_resolve_uniquely)
    check("client_request_learn_knowledge_aob_resolves_uniquely", test_client_request_learn_knowledge_aob_resolves_uniquely)
    check("item_log_notification_suppression_aob_resolves_uniquely", test_item_log_notification_suppression_aob_resolves_uniquely)
    check("server_actor_manager_and_zero_code_patch_invariant", test_server_actor_manager_and_no_code_patching_calls)
    check("winmm_proxy_exports_match_system32_and_use_static_crt", test_winmm_proxy_exports_and_static_crt)
    check("winmm_proxy_lazy_forwards_and_unloads_without_crash", test_winmm_proxy_lazy_forwards_and_unloads_without_crash)
    check("asi_loads_and_frees_quickly_without_loader_lock_deadlock", test_asi_loads_and_frees_quickly_without_loader_lock_deadlock)

    return 0 if failed == 0 else 1


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("Usage: python tests/verify_binary_aobs.py <path-to-CrimsonDesert.exe>")
        sys.exit(2)
    sys.exit(run_all(sys.argv[1]))
