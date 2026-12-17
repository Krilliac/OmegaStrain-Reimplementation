cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED OMEGA_ASSETC_EXECUTABLE OR OMEGA_ASSETC_EXECUTABLE STREQUAL "")
    message(FATAL_ERROR "OMEGA_ASSETC_EXECUTABLE is required")
endif()
if(NOT IS_ABSOLUTE "${OMEGA_ASSETC_EXECUTABLE}" OR
   NOT EXISTS "${OMEGA_ASSETC_EXECUTABLE}" OR
   IS_DIRECTORY "${OMEGA_ASSETC_EXECUTABLE}")
    message(FATAL_ERROR "OMEGA_ASSETC_EXECUTABLE must name an existing absolute file")
endif()
if(NOT DEFINED OMEGA_TEST_WORK_ROOT OR OMEGA_TEST_WORK_ROOT STREQUAL "")
    message(FATAL_ERROR "OMEGA_TEST_WORK_ROOT is required")
endif()

find_program(OMEGA_PYTHON_EXECUTABLE NAMES python3 python REQUIRED)

file(REMOVE_RECURSE "${OMEGA_TEST_WORK_ROOT}")
file(MAKE_DIRECTORY "${OMEGA_TEST_WORK_ROOT}")

set(fixture_gen_script "${OMEGA_TEST_WORK_ROOT}/make_assetc_fixtures.py")
file(WRITE "${fixture_gen_script}" [=[
import pathlib, struct, sys

root = pathlib.Path(sys.argv[1])
strict_tree = root / "canary_strict_tree_54321"
mixed_tree = root / "canary_mixed_tree_98765"
strict_tree.mkdir(parents=True, exist_ok=True)
mixed_tree.mkdir(parents=True, exist_ok=True)

def make_synthetic_col() -> bytes:
    buf = bytearray(176)
    buf[0:3] = b"COL"
    buf[3] = 5
    struct.pack_into("<11I", buf, 4, 0, 48, 1, 48, 1, 96, 3, 112, 160, 1, 176)
    struct.pack_into("<8f", buf, 48, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 0.0, 1.0)
    struct.pack_into("<2I", buf, 80, 1, 160)
    struct.pack_into("<I4HI", buf, 96, 0x7F800000, 0, 1, 2, 0xFFFF, 0xA5A55A5A)
    struct.pack_into("<12f", buf, 112,
        0.0, 0.0, 0.0, 1.0,
        1.0, 0.0, 0.0, 1.0,
        0.0, 1.0, 0.0, 1.0)
    struct.pack_into("<I", buf, 160, 0)
    return bytes(buf)

def make_synthetic_vag() -> bytes:
    buf = bytearray(48 + 16)
    buf[0:4] = b"VAGp"
    struct.pack_into(">IIII", buf, 4, 0x20, 0, 16, 22050)
    return bytes(buf)

def make_synthetic_tdx() -> bytes:
    width, height = 16, 16
    desc_bytes = 128
    primary_base = 0x20
    secondary_base = 0x20
    primary_start = primary_base + desc_bytes
    plane_bytes = width * height * 3
    stride = primary_start + plane_bytes
    buf = bytearray(64 + stride)
    struct.pack_into("<8H", buf, 0x00, 5, 0, width, height, 24, 0x01, 1, plane_bytes // 256)
    struct.pack_into("<3H", buf, 0x22, 1, 1, 0)
    struct.pack_into("<2HI", buf, 0x34, desc_bytes, 0, stride)
    blk = 64
    struct.pack_into("<I", buf, blk + 0x00, 0x20)
    struct.pack_into("<2I", buf, blk + 0x18, primary_base, secondary_base)
    obj = blk + primary_base + 0x20
    struct.pack_into("<I", buf, obj + 0x04, 0x01 << 24)
    struct.pack_into("<I", buf, obj + 0x20, width)
    struct.pack_into("<I", buf, obj + 0x24, height)
    struct.pack_into("<I", buf, obj + 0x40, plane_bytes // 4)
    struct.pack_into("<I", buf, obj + 0x54, 0)
    for i in range(plane_bytes):
        buf[blk + primary_start + i] = (0x41 + i) & 0xFF
    return bytes(buf)

def make_synthetic_vum() -> bytes:
    names_end = 132
    materials_end = 316
    payload_a = 368
    payload_b = 384
    primary_end = 432
    meta_t = materials_end
    meta_q = materials_end + 16
    meta_p = materials_end + 32
    inactive = 0xFFFFFFFF

    buf = bytearray(448)
    buf[0:4] = b"VUMS"
    struct.pack_into("<I", buf, 4, 2)
    struct.pack_into("<5I", buf, 12, 3, 1, 2, 2, 1)
    struct.pack_into("<5I", buf, 80, names_end, materials_end, primary_end, payload_a, payload_b)
    buf[112:120] = b"BASE.TDX"
    buf[121:131] = b"DETAIL.TDX"

    def write_material(off: int, ids: tuple[int, ...]) -> None:
        buf[off:off + 4] = b"MTRL"
        struct.pack_into("<I", buf, off + 68, inactive)
        struct.pack_into("<I", buf, off + 84, inactive)
        for slot in range(3):
            struct.pack_into("<I", buf, off + 56 + slot * 4, ids[slot] if slot < len(ids) else inactive)
            struct.pack_into("<I", buf, off + 72 + slot * 4, inactive)
        struct.pack_into("<I", buf, off + 72, 2)
        if len(ids) == 3:
            struct.pack_into("<I", buf, off + 76, 12)
            struct.pack_into("<I", buf, off + 80, 14)
        struct.pack_into("<I", buf, off + 88, len(ids))

    write_material(names_end, (0,))
    write_material(names_end + 92, (1, 0, 1))
    struct.pack_into("<I", buf, meta_t + 8, meta_q)
    struct.pack_into("<I", buf, meta_q + 4, payload_a)
    struct.pack_into("<I", buf, payload_a + 4, payload_b + 16)
    struct.pack_into("<I", buf, meta_q + 12, payload_b + 32)
    struct.pack_into("<I", buf, meta_p, payload_b + 36)
    struct.pack_into("<I", buf, meta_p + 8, payload_b + 40)
    struct.pack_into("<I", buf, meta_p + 12, payload_b + 44)
    return bytes(buf)

col_bytes = make_synthetic_col()
vag_bytes = make_synthetic_vag()
tdx_bytes = make_synthetic_tdx()
vum_bytes = make_synthetic_vum()
tbl_bytes = bytes([0xA5] * 128 + [0] * 16)

# Strict tree: valid .col + valid .vag + inspection-only .tbl
(strict_tree / "canary_level_secret.col").write_bytes(col_bytes)
(strict_tree / "canary_audio_secret.vag").write_bytes(vag_bytes)
(strict_tree / "canary_table_secret.tbl").write_bytes(tbl_bytes)

# Mixed tree: all 4 cookable families + inspection-only .tbl + unsupported .dat + malformed .col
(mixed_tree / "canary_geom_secret.col").write_bytes(col_bytes)
(mixed_tree / "canary_sound_secret.vag").write_bytes(vag_bytes)
(mixed_tree / "canary_tex_secret.tdx").write_bytes(tdx_bytes)
(mixed_tree / "canary_mat_secret.vum").write_bytes(vum_bytes)
(mixed_tree / "canary_passive_secret.tbl").write_bytes(tbl_bytes)
(mixed_tree / "canary_unknown_secret.dat").write_bytes(b"SECRET_CANARY_BYTES")
(mixed_tree / "canary_corrupt_secret.col").write_bytes(b"BAD_COL_PAYLOAD")

def make_hog(members):
    count = len(members)
    offsets_off = 0x14
    names_off = offsets_off + (count + 1) * 4
    name_table = bytearray()
    for name, _ in members:
        name_table.extend(name.encode("ascii") + b"\x00")
    while (names_off + len(name_table)) % 16 != 0:
        name_table.append(0)
    data_off = names_off + len(name_table)
    hog = bytearray(struct.pack("<5I", 0x4052673D, count, offsets_off, names_off, data_off))
    cursor = 0
    hog.extend(struct.pack("<I", cursor))
    for _, payload in members:
        cursor += len(payload)
        hog.extend(struct.pack("<I", cursor))
    hog.extend(name_table)
    for _, payload in members:
        hog.extend(payload)
    return bytes(hog)

def make_synthetic_level_pop() -> bytes:
    pop = bytearray()
    pop.extend(struct.pack("<I", 70))
    pop.extend(b"TER:")
    pop.extend(struct.pack("<III", 1, 4, 10))
    pop.extend(b"CELLA.VUM\x00")
    while len(pop) % 4 != 0:
        pop.append(0)
    pop.extend(b"GOB:")
    return bytes(pop)

def build_iso9660(tree):
    iso_sec = 2048
    dirs = []
    files = []

    def flatten(node, parent_idx, name):
        idx = len(dirs)
        node_files, node_subdirs = node
        dirs.append({"name": name, "parent": parent_idx, "files": [], "subdirs": [], "sec": 0, "size": iso_sec})
        for fname, fdata in node_files:
            fidx = len(files)
            files.append({"name": fname, "data": fdata, "sec": 0})
            dirs[idx]["files"].append(fidx)
        for sname, snode in node_subdirs:
            sidx = flatten(snode, idx, sname)
            dirs[idx]["subdirs"].append(sidx)
        return idx

    flatten(tree, 0, "")

    def rec_len(ident_len):
        return 33 + ident_len + (1 if ident_len % 2 == 0 else 0)

    next_sec = 20
    for d in dirs:
        cur = rec_len(1) + rec_len(1)
        for fidx in d["files"]:
            rl = rec_len(len(files[fidx]["name"]) + 2)
            if (cur % iso_sec) + rl > iso_sec:
                cur = ((cur + iso_sec - 1) // iso_sec) * iso_sec
            cur += rl
        for sidx in d["subdirs"]:
            rl = rec_len(len(dirs[sidx]["name"]))
            if (cur % iso_sec) + rl > iso_sec:
                cur = ((cur + iso_sec - 1) // iso_sec) * iso_sec
            cur += rl
        secs = max(1, (cur + iso_sec - 1) // iso_sec)
        d["sec"] = next_sec
        d["size"] = secs * iso_sec
        next_sec += secs

    for f in files:
        secs = max(1, (len(f["data"]) + iso_sec - 1) // iso_sec)
        f["sec"] = next_sec
        next_sec += secs

    vol_secs = next_sec
    iso = bytearray(vol_secs * iso_sec)

    def write_both16(buf, off, val):
        struct.pack_into("<H", buf, off, val)
        struct.pack_into(">H", buf, off + 2, val)

    def write_both32(buf, off, val):
        struct.pack_into("<I", buf, off, val)
        struct.pack_into(">I", buf, off + 4, val)

    def write_dir_rec(buf, cursor, extent_sec, data_len, is_dir, ident):
        rl = rec_len(len(ident))
        buf[cursor] = rl
        write_both32(buf, cursor + 2, extent_sec)
        write_both32(buf, cursor + 10, data_len)
        buf[cursor + 25] = 0x02 if is_dir else 0x00
        write_both16(buf, cursor + 28, 1)
        buf[cursor + 32] = len(ident)
        buf[cursor + 33:cursor + 33 + len(ident)] = ident
        return cursor + rl

    pvd = 16 * iso_sec
    iso[pvd] = 1
    iso[pvd + 1:pvd + 6] = b"CD001"
    iso[pvd + 6] = 1
    write_both32(iso, pvd + 80, vol_secs)
    write_both16(iso, pvd + 120, 1)
    write_both16(iso, pvd + 124, 1)
    write_both16(iso, pvd + 128, iso_sec)
    iso[pvd + 881] = 1
    write_dir_rec(iso, pvd + 156, dirs[0]["sec"], dirs[0]["size"], True, b"\x00")

    term = 17 * iso_sec
    iso[term] = 0xFF
    iso[term + 1:term + 6] = b"CD001"
    iso[term + 6] = 1

    for d in dirs:
        base = d["sec"] * iso_sec
        cur = base
        parent = dirs[d["parent"]]
        cur = write_dir_rec(iso, cur, d["sec"], d["size"], True, b"\x00")
        cur = write_dir_rec(iso, cur, parent["sec"], parent["size"], True, b"\x01")
        for fidx in d["files"]:
            ident = (files[fidx]["name"] + ";1").encode("ascii")
            rl = rec_len(len(ident))
            if ((cur - base) % iso_sec) + rl > iso_sec:
                cur = base + (((cur - base) + iso_sec - 1) // iso_sec) * iso_sec
            cur = write_dir_rec(iso, cur, files[fidx]["sec"], len(files[fidx]["data"]), False, ident)
        for sidx in d["subdirs"]:
            ident = dirs[sidx]["name"].encode("ascii")
            rl = rec_len(len(ident))
            if ((cur - base) % iso_sec) + rl > iso_sec:
                cur = base + (((cur - base) + iso_sec - 1) // iso_sec) * iso_sec
            cur = write_dir_rec(iso, cur, dirs[sidx]["sec"], dirs[sidx]["size"], True, ident)

    for f in files:
        off = f["sec"] * iso_sec
        iso[off:off + len(f["data"])] = f["data"]

    return bytes(iso)

cell_hog = make_hog([
    ("CELLA.VUM", vum_bytes),
    ("ALPHA.COL", col_bytes),
])
system_cnf_bytes = b"BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"
boot_elf_bytes = b"synthetic boot placeholder"
level_pop_bytes = make_synthetic_level_pop()
level_data_hog = make_hog([("CELLA.HOG", cell_hog)])
level_tex_hog = make_hog([("BASE.TDX", tdx_bytes)])
level_maptex_hog = make_hog([])
level_sfx_hog = make_hog([("SOUND.VAG", vag_bytes)])

level_iso_bytes = build_iso9660((
    [
        ("SYSTEM.CNF", system_cnf_bytes),
        ("SCUS_972.64", boot_elf_bytes),
    ],
    [
        ("GAMEDATA", (
            [],
            [
                ("MINSK", (
                    [
                        ("DATA.POP", level_pop_bytes),
                        ("DATA.HOG", level_data_hog),
                        ("TEX.HOG", level_tex_hog),
                        ("MAPTEX.HOG", level_maptex_hog),
                        ("SFX.HOG", level_sfx_hog),
                    ],
                    [],
                )),
            ],
        )),
    ],
))
(root / "canary_level_disc_secret.iso").write_bytes(level_iso_bytes)

bad_tdx_iso_bytes = build_iso9660((
    [
        ("SYSTEM.CNF", system_cnf_bytes),
        ("SCUS_972.64", boot_elf_bytes),
    ],
    [
        ("GAMEDATA", (
            [],
            [
                ("MINSK", (
                    [
                        ("DATA.POP", level_pop_bytes),
                        ("DATA.HOG", level_data_hog),
                        ("TEX.HOG", make_hog([("BADTEX.TDX", b"CORRUPT_TDX_CANARY_PAYLOAD")])),
                        ("MAPTEX.HOG", level_maptex_hog),
                        ("SFX.HOG", level_sfx_hog),
                    ],
                    [],
                )),
            ],
        )),
    ],
))
(root / "canary_bad_tdx_secret.iso").write_bytes(bad_tdx_iso_bytes)

level_dir_root = root / "canary_level_dir_secret"
level_dir_minsk = level_dir_root / "GAMEDATA" / "MINSK"
level_dir_minsk.mkdir(parents=True, exist_ok=True)
(level_dir_root / "SYSTEM.CNF").write_bytes(system_cnf_bytes)
(level_dir_root / "SCUS_972.64").write_bytes(boot_elf_bytes)
(level_dir_minsk / "DATA.POP").write_bytes(level_pop_bytes)
(level_dir_minsk / "DATA.HOG").write_bytes(level_data_hog)
(level_dir_minsk / "TEX.HOG").write_bytes(level_tex_hog)
(level_dir_minsk / "MAPTEX.HOG").write_bytes(level_maptex_hog)
(level_dir_minsk / "SFX.HOG").write_bytes(level_sfx_hog)
]=])

execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${fixture_gen_script}" "${OMEGA_TEST_WORK_ROOT}"
    RESULT_VARIABLE gen_rc
    OUTPUT_VARIABLE gen_out
    ERROR_VARIABLE gen_err
)
if(NOT gen_rc STREQUAL "0")
    message(FATAL_ERROR "fixture generation failed (rc=${gen_rc}): ${gen_out}\n${gen_err}")
endif()

function(normalize_text out_var raw_text)
    string(REPLACE "\r\n" "\n" norm "${raw_text}")
    string(REPLACE "\r" "\n" norm "${norm}")
    set(${out_var} "${norm}" PARENT_SCOPE)
endfunction()

function(assert_no_canary text context)
    foreach(needle IN ITEMS "canary_" "SECRET_CANARY_BYTES" "${OMEGA_TEST_WORK_ROOT}")
        string(FIND "${text}" "${needle}" pos)
        if(NOT pos EQUAL -1)
            message(FATAL_ERROR "${context}: leaked canary token '${needle}' in output:\n${text}")
        endif()
    endforeach()
endfunction()

set(strict_tree "${OMEGA_TEST_WORK_ROOT}/canary_strict_tree_54321")
set(mixed_tree "${OMEGA_TEST_WORK_ROOT}/canary_mixed_tree_98765")
set(strict_pkg "${OMEGA_TEST_WORK_ROOT}/canary_strict_pkg.oocook")
set(strict_fail_pkg "${OMEGA_TEST_WORK_ROOT}/canary_strict_fail_pkg.oocook")
set(mixed_pkg "${OMEGA_TEST_WORK_ROOT}/canary_mixed_pkg.oocook")
set(corrupt_pkg "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_pkg.oocook")
set(export_dir "${OMEGA_TEST_WORK_ROOT}/canary_export_out")

# ---------------------------------------------------------------------------
# 1. cook-tree --strict succeeds on valid + inspection-only tree
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${strict_tree}" --output "${strict_pkg}" --strict
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    TIMEOUT 15
)
normalize_text(out "${out}")
normalize_text(err "${err}")
if(NOT rc STREQUAL "0" OR NOT err STREQUAL "")
    message(FATAL_ERROR "strict cook-tree failed (rc=${rc}): stdout=[${out}] stderr=[${err}]")
endif()
assert_no_canary("${out}" "strict cook-tree stdout")
assert_no_canary("${err}" "strict cook-tree stderr")

string(JSON s_ver GET "${out}" schema_version)
string(JSON s_cmd GET "${out}" command)
string(JSON s_chunks GET "${out}" chunk_count)
string(JSON s_insp GET "${out}" inspection_only_files)
string(JSON s_unsup GET "${out}" unsupported_files)
string(JSON s_fail GET "${out}" failed_files)
string(JSON s_bytes GET "${out}" package_bytes)
string(JSON s_sha GET "${out}" sha256)
string(JSON s_spatial GET "${out}" chunk_counts spatial_mesh)
string(JSON s_pcm GET "${out}" chunk_counts mono_pcm16)
if(NOT s_ver STREQUAL "1" OR
   NOT s_cmd STREQUAL "cook-tree" OR
   NOT s_chunks STREQUAL "2" OR
   NOT s_insp STREQUAL "1" OR
   NOT s_unsup STREQUAL "0" OR
   NOT s_fail STREQUAL "0" OR
   NOT s_spatial STREQUAL "1" OR
   NOT s_pcm STREQUAL "1")
    message(FATAL_ERROR "strict cook-tree manifest mismatch: ${out}")
endif()
string(LENGTH "${s_sha}" s_sha_len)
if(NOT s_sha_len EQUAL 64)
    message(FATAL_ERROR "expected 64-char sha256 hex digest, got: ${s_sha}")
endif()

# ---------------------------------------------------------------------------
# 2. verify-package matches sha256 and package_bytes identically
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" verify-package "${strict_pkg}"
    RESULT_VARIABLE rc_v
    OUTPUT_VARIABLE out_v
    ERROR_VARIABLE err_v
    TIMEOUT 15
)
normalize_text(out_v "${out_v}")
normalize_text(err_v "${err_v}")
if(NOT rc_v STREQUAL "0" OR NOT err_v STREQUAL "")
    message(FATAL_ERROR "verify-package failed (rc=${rc_v}): stdout=[${out_v}] stderr=[${err_v}]")
endif()
assert_no_canary("${out_v}" "verify-package stdout")
assert_no_canary("${err_v}" "verify-package stderr")

string(JSON v_valid GET "${out_v}" valid)
string(JSON v_chunks GET "${out_v}" chunk_count)
string(JSON v_bytes GET "${out_v}" package_bytes)
string(JSON v_sha GET "${out_v}" sha256)
if((NOT v_valid STREQUAL "ON" AND NOT v_valid STREQUAL "true") OR
   NOT v_chunks STREQUAL "2" OR
   NOT v_bytes STREQUAL "${s_bytes}" OR
   NOT v_sha STREQUAL "${s_sha}")
    message(FATAL_ERROR "verify-package summary mismatch: ${out_v}")
endif()

# ---------------------------------------------------------------------------
# 3. 1-bit flip causes verify-package failure (exit != 0, empty stdout)
# ---------------------------------------------------------------------------
set(flip_script "${OMEGA_TEST_WORK_ROOT}/flip_bit.py")
file(WRITE "${flip_script}" [=[
import pathlib, sys
src = bytearray(pathlib.Path(sys.argv[1]).read_bytes())
src[-1] ^= 0x01
pathlib.Path(sys.argv[2]).write_bytes(bytes(src))
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${flip_script}" "${strict_pkg}" "${corrupt_pkg}"
    RESULT_VARIABLE flip_rc
)
if(NOT flip_rc STREQUAL "0")
    message(FATAL_ERROR "flip_bit helper failed")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" verify-package "${corrupt_pkg}"
    RESULT_VARIABLE rc_bad
    OUTPUT_VARIABLE out_bad
    ERROR_VARIABLE err_bad
    TIMEOUT 15
)
if(rc_bad STREQUAL "0" OR NOT out_bad STREQUAL "")
    message(FATAL_ERROR "1-bit flipped package must fail verify-package with empty stdout (rc=${rc_bad})")
endif()
assert_no_canary("${err_bad}" "corrupt verify-package stderr")

# ---------------------------------------------------------------------------
# 4. export-package emits valid glTF (.glb) and RIFF/WAVE (.wav) files
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${strict_pkg}" --out-dir "${export_dir}"
    RESULT_VARIABLE rc_exp
    OUTPUT_VARIABLE out_exp
    ERROR_VARIABLE err_exp
    TIMEOUT 15
)
normalize_text(out_exp "${out_exp}")
normalize_text(err_exp "${err_exp}")
if(NOT rc_exp STREQUAL "0" OR NOT err_exp STREQUAL "")
    message(FATAL_ERROR "export-package failed (rc=${rc_exp}): stdout=[${out_exp}] stderr=[${err_exp}]")
endif()
assert_no_canary("${out_exp}" "export-package stdout")
assert_no_canary("${err_exp}" "export-package stderr")

string(JSON e_glb GET "${out_exp}" exported_glb)
string(JSON e_wav GET "${out_exp}" exported_wav)
string(JSON e_skip GET "${out_exp}" skipped_chunks)
if(NOT e_glb STREQUAL "1" OR NOT e_wav STREQUAL "1" OR NOT e_skip STREQUAL "0")
    message(FATAL_ERROR "export-package count mismatch: ${out_exp}")
endif()

set(verify_exports_script "${OMEGA_TEST_WORK_ROOT}/verify_exports.py")
file(WRITE "${verify_exports_script}" [=[
import pathlib, struct, sys
out_dir = pathlib.Path(sys.argv[1])
glb_path = out_dir / "chunk_0000.glb"
wav_path = out_dir / "chunk_0001.wav"
assert glb_path.is_file(), "missing chunk_0000.glb"
assert wav_path.is_file(), "missing chunk_0001.wav"
glb = glb_path.read_bytes()
assert len(glb) >= 20, f"glb too short: {len(glb)}"
magic, version, total_len = struct.unpack_from("<4sII", glb, 0)
assert magic == b"glTF" and version == 2 and total_len == len(glb), f"bad glb header: {magic!r} v={version} len={total_len}/{len(glb)}"
wav = wav_path.read_bytes()
assert len(wav) >= 44, f"wav too short: {len(wav)}"
riff, riff_size, wave = struct.unpack_from("<4sI4s", wav, 0)
assert riff == b"RIFF" and wave == b"WAVE" and riff_size + 8 == len(wav), f"bad wav header: {riff!r} {wave!r}"
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_exports_script}" "${export_dir}"
    RESULT_VARIABLE exp_verify_rc
    OUTPUT_VARIABLE exp_verify_out
    ERROR_VARIABLE exp_verify_err
)
if(NOT exp_verify_rc STREQUAL "0")
    message(FATAL_ERROR "exported file header verification failed: ${exp_verify_out}\n${exp_verify_err}")
endif()

# ---------------------------------------------------------------------------
# 5. Mixed tree: --strict rejects unsupported/failed files without writing pkg;
#    non-strict cooks all 4 families (.col/.vum/.tdx/.vag) and reports counts
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${mixed_tree}" --output "${strict_fail_pkg}" --strict
    RESULT_VARIABLE rc_sf
    OUTPUT_VARIABLE out_sf
    ERROR_VARIABLE err_sf
    TIMEOUT 15
)
if(NOT rc_sf STREQUAL "2" OR NOT out_sf STREQUAL "")
    message(FATAL_ERROR "mixed tree --strict expected rc=2 and empty stdout (rc=${rc_sf})")
endif()
if(EXISTS "${strict_fail_pkg}")
    message(FATAL_ERROR "failed --strict cook-tree must not create output package")
endif()
assert_no_canary("${err_sf}" "strict-fail stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${mixed_tree}" --output "${mixed_pkg}"
    RESULT_VARIABLE rc_m
    OUTPUT_VARIABLE out_m
    ERROR_VARIABLE err_m
    TIMEOUT 15
)
normalize_text(out_m "${out_m}")
normalize_text(err_m "${err_m}")
if(NOT rc_m STREQUAL "0" OR NOT err_m STREQUAL "")
    message(FATAL_ERROR "non-strict mixed cook-tree failed (rc=${rc_m}): stdout=[${out_m}] stderr=[${err_m}]")
endif()
assert_no_canary("${out_m}" "mixed cook-tree stdout")
assert_no_canary("${err_m}" "mixed cook-tree stderr")

string(JSON m_chunks GET "${out_m}" chunk_count)
string(JSON m_insp GET "${out_m}" inspection_only_files)
string(JSON m_unsup GET "${out_m}" unsupported_files)
string(JSON m_fail GET "${out_m}" failed_files)
string(JSON m_sp GET "${out_m}" chunk_counts spatial_mesh)
string(JSON m_mc GET "${out_m}" chunk_counts material_catalog)
string(JSON m_tx GET "${out_m}" chunk_counts texture_storage)
string(JSON m_pc GET "${out_m}" chunk_counts mono_pcm16)
if(NOT m_chunks STREQUAL "4" OR
   NOT m_insp STREQUAL "1" OR
   NOT m_unsup STREQUAL "1" OR
   NOT m_fail STREQUAL "1" OR
   NOT m_sp STREQUAL "1" OR
   NOT m_mc STREQUAL "1" OR
   NOT m_tx STREQUAL "1" OR
   NOT m_pc STREQUAL "1")
    message(FATAL_ERROR "mixed cook-tree manifest mismatch: ${out_m}")
endif()

# Export mixed package: chunk_0000.glb + chunk_0003.wav, skipping MaterialCatalog + TextureStorage.
set(mixed_export_dir "${OMEGA_TEST_WORK_ROOT}/canary_mixed_export_out")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${mixed_pkg}" --out-dir "${mixed_export_dir}"
    RESULT_VARIABLE rc_mexp
    OUTPUT_VARIABLE out_mexp
    ERROR_VARIABLE err_mexp
    TIMEOUT 15
)
normalize_text(out_mexp "${out_mexp}")
normalize_text(err_mexp "${err_mexp}")
if(NOT rc_mexp STREQUAL "0" OR NOT err_mexp STREQUAL "")
    message(FATAL_ERROR "mixed export-package failed (rc=${rc_mexp}): stdout=[${out_mexp}] stderr=[${err_mexp}]")
endif()
assert_no_canary("${out_mexp}" "mixed export-package stdout")
string(JSON me_glb GET "${out_mexp}" exported_glb)
string(JSON me_wav GET "${out_mexp}" exported_wav)
string(JSON me_skip GET "${out_mexp}" skipped_chunks)
if(NOT me_glb STREQUAL "1" OR NOT me_wav STREQUAL "1" OR NOT me_skip STREQUAL "2")
    message(FATAL_ERROR "mixed export-package count mismatch: ${out_mexp}")
endif()
if(NOT EXISTS "${mixed_export_dir}/chunk_0000.glb" OR NOT EXISTS "${mixed_export_dir}/chunk_0003.wav")
    message(FATAL_ERROR "mixed export-package missing deterministic chunk_0000.glb / chunk_0003.wav")
endif()

# Verify usage error returns rc=64 with empty stdout.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${strict_tree}" --bogus "${strict_pkg}"
    RESULT_VARIABLE rc_usage
    OUTPUT_VARIABLE out_usage
    ERROR_VARIABLE err_usage
    TIMEOUT 10
)
if(NOT rc_usage STREQUAL "64" OR NOT out_usage STREQUAL "")
    message(FATAL_ERROR "bad flag expected rc=64 and empty stdout (got rc=${rc_usage})")
endif()
assert_no_canary("${err_usage}" "usage error stderr")

# Verify repeat cook-tree determinism (identical sha256 and package_bytes).
set(strict_pkg_repeat "${OMEGA_TEST_WORK_ROOT}/canary_strict_pkg_repeat.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${strict_tree}" --output "${strict_pkg_repeat}" --strict
    RESULT_VARIABLE rc_rep
    OUTPUT_VARIABLE out_rep
    ERROR_VARIABLE err_rep
    TIMEOUT 15
)
normalize_text(out_rep "${out_rep}")
normalize_text(err_rep "${err_rep}")
if(NOT rc_rep STREQUAL "0" OR NOT err_rep STREQUAL "")
    message(FATAL_ERROR "repeat cook-tree failed (rc=${rc_rep})")
endif()
string(JSON rep_sha GET "${out_rep}" sha256)
string(JSON rep_bytes GET "${out_rep}" package_bytes)
if(NOT rep_sha STREQUAL "${s_sha}" OR NOT rep_bytes STREQUAL "${s_bytes}")
    message(FATAL_ERROR "repeat cook-tree not bit-deterministic: ${out_rep}")
endif()

# Verify symlink/junction rejection on --out-dir and inside <source-dir>.
set(link_test_script "${OMEGA_TEST_WORK_ROOT}/make_link.py")
file(WRITE "${link_test_script}" [=[
import os, pathlib, subprocess, sys
mode, link_path_str, target_path_str = sys.argv[1], sys.argv[2], sys.argv[3]
link_path = pathlib.Path(link_path_str)
target_path = pathlib.Path(target_path_str)
if os.name == "nt":
    res = subprocess.run(["cmd", "/c", "mklink", "/J", str(link_path), str(target_path)],
                         capture_output=True, text=True)
    sys.exit(res.returncode)
else:
    os.symlink(target_path, link_path, target_is_directory=(mode == "dir"))
]=])
set(link_target_dir "${OMEGA_TEST_WORK_ROOT}/canary_link_target")
set(link_out_dir "${OMEGA_TEST_WORK_ROOT}/canary_link_out")
file(MAKE_DIRECTORY "${link_target_dir}")
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${link_test_script}" dir "${link_out_dir}" "${link_target_dir}"
    RESULT_VARIABLE link_rc
)
if(NOT link_rc STREQUAL "0")
    message(FATAL_ERROR "failed to create test junction/symlink for --out-dir (rc=${link_rc})")
endif()
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${strict_pkg}" --out-dir "${link_out_dir}"
    RESULT_VARIABLE rc_link_exp
    OUTPUT_VARIABLE out_link_exp
    ERROR_VARIABLE err_link_exp
    TIMEOUT 10
)
if(NOT rc_link_exp STREQUAL "1" OR NOT out_link_exp STREQUAL "")
    message(FATAL_ERROR "export-package must reject symlink/junction --out-dir with rc=1 (got rc=${rc_link_exp})")
endif()
assert_no_canary("${err_link_exp}" "junction export-package stderr")

set(link_src_tree "${OMEGA_TEST_WORK_ROOT}/canary_link_src_tree")
file(MAKE_DIRECTORY "${link_src_tree}")
set(link_src_child "${link_src_tree}/canary_junction_child")
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${link_test_script}" dir "${link_src_child}" "${link_target_dir}"
    RESULT_VARIABLE link_rc2
)
if(NOT link_rc2 STREQUAL "0")
    message(FATAL_ERROR "failed to create test junction/symlink inside source tree (rc=${link_rc2})")
endif()
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${link_src_tree}" --output "${OMEGA_TEST_WORK_ROOT}/canary_link_out.oocook"
    RESULT_VARIABLE rc_link_cook
    OUTPUT_VARIABLE out_link_cook
    ERROR_VARIABLE err_link_cook
    TIMEOUT 10
)
if(NOT rc_link_cook STREQUAL "1" OR NOT out_link_cook STREQUAL "")
    message(FATAL_ERROR "cook-tree must reject symlink/junction entry with rc=1 (got rc=${rc_link_cook})")
endif()
assert_no_canary("${err_link_cook}" "junction cook-tree stderr")

# Verify intermediate ancestor junction (<junction>/existing_child and <junction>/new_child)
# is rejected across export-package, cook-tree (source & output), and verify-package.
set(nested_child_target "${link_target_dir}/canary_nested_existing_child")
file(MAKE_DIRECTORY "${nested_child_target}")
file(COPY_FILE "${strict_pkg}" "${nested_child_target}/canary_nested_pkg.oocook")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${strict_pkg}" --out-dir "${link_out_dir}/canary_nested_existing_child"
    RESULT_VARIABLE rc_anc_exp1
    OUTPUT_VARIABLE out_anc_exp1
    ERROR_VARIABLE err_anc_exp1
    TIMEOUT 10
)
if(NOT rc_anc_exp1 STREQUAL "1" OR NOT out_anc_exp1 STREQUAL "")
    message(FATAL_ERROR "export-package must reject <junction>/existing_child with rc=1 (got rc=${rc_anc_exp1})")
endif()
assert_no_canary("${err_anc_exp1}" "ancestor junction existing_child export stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${strict_pkg}" --out-dir "${link_out_dir}/canary_nested_new_child"
    RESULT_VARIABLE rc_anc_exp2
    OUTPUT_VARIABLE out_anc_exp2
    ERROR_VARIABLE err_anc_exp2
    TIMEOUT 10
)
if(NOT rc_anc_exp2 STREQUAL "1" OR NOT out_anc_exp2 STREQUAL "")
    message(FATAL_ERROR "export-package must reject <junction>/new_child with rc=1 (got rc=${rc_anc_exp2})")
endif()
assert_no_canary("${err_anc_exp2}" "ancestor junction new_child export stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${link_out_dir}/canary_nested_existing_child" --output "${OMEGA_TEST_WORK_ROOT}/canary_anc_out.oocook"
    RESULT_VARIABLE rc_anc_src
    OUTPUT_VARIABLE out_anc_src
    ERROR_VARIABLE err_anc_src
    TIMEOUT 10
)
if(NOT rc_anc_src STREQUAL "1" OR NOT out_anc_src STREQUAL "")
    message(FATAL_ERROR "cook-tree must reject <junction>/existing_child source dir with rc=1 (got rc=${rc_anc_src})")
endif()
assert_no_canary("${err_anc_src}" "ancestor junction cook-tree source stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${strict_tree}" --output "${link_out_dir}/canary_nested_existing_child/canary_out.oocook"
    RESULT_VARIABLE rc_anc_out
    OUTPUT_VARIABLE out_anc_out
    ERROR_VARIABLE err_anc_out
    TIMEOUT 10
)
if(NOT rc_anc_out STREQUAL "1" OR NOT out_anc_out STREQUAL "")
    message(FATAL_ERROR "cook-tree must reject <junction>/existing_child output file with rc=1 (got rc=${rc_anc_out})")
endif()
assert_no_canary("${err_anc_out}" "ancestor junction cook-tree output stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" verify-package "${link_out_dir}/canary_nested_existing_child/canary_nested_pkg.oocook"
    RESULT_VARIABLE rc_anc_ver
    OUTPUT_VARIABLE out_anc_ver
    ERROR_VARIABLE err_anc_ver
    TIMEOUT 10
)
if(NOT rc_anc_ver STREQUAL "1" OR NOT out_anc_ver STREQUAL "")
    message(FATAL_ERROR "verify-package must reject <junction>/existing_child/pkg with rc=1 (got rc=${rc_anc_ver})")
endif()
assert_no_canary("${err_anc_ver}" "ancestor junction verify-package stderr")

# ---------------------------------------------------------------------------
# 6. cook-scene: SDK-6 samples/sdk6/training_courtyard.ooscene end-to-end
#    cook -> verify -> determinism -> export (.glb + .wav) -> malformed -> junction
# ---------------------------------------------------------------------------
get_filename_component(OMEGA_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(sample_scene "${OMEGA_REPO_ROOT}/samples/sdk6/training_courtyard.ooscene")
if(NOT EXISTS "${sample_scene}")
    message(FATAL_ERROR "missing SDK-6 sample scene: ${sample_scene}")
endif()

set(sample_pkg "${OMEGA_TEST_WORK_ROOT}/canary_sample_scene.oocook")
set(sample_pkg_repeat "${OMEGA_TEST_WORK_ROOT}/canary_sample_scene_repeat.oocook")
set(sample_export_dir "${OMEGA_TEST_WORK_ROOT}/canary_sample_export")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${sample_pkg}"
    RESULT_VARIABLE rc_cs
    OUTPUT_VARIABLE out_cs
    ERROR_VARIABLE err_cs
    TIMEOUT 15
)
normalize_text(out_cs "${out_cs}")
normalize_text(err_cs "${err_cs}")
if(NOT rc_cs STREQUAL "0" OR NOT err_cs STREQUAL "")
    message(FATAL_ERROR "cook-scene failed (rc=${rc_cs}): stdout=[${out_cs}] stderr=[${err_cs}]")
endif()
assert_no_canary("${out_cs}" "cook-scene stdout")
assert_no_canary("${err_cs}" "cook-scene stderr")
string(FIND "${out_cs}" "training_courtyard" leak_sample_name)
if(NOT leak_sample_name EQUAL -1)
    message(FATAL_ERROR "cook-scene stdout leaked source filename: ${out_cs}")
endif()

string(JSON cs_ver GET "${out_cs}" schema_version)
string(JSON cs_cmd GET "${out_cs}" command)
string(JSON cs_chunks GET "${out_cs}" chunk_count)
string(JSON cs_bytes GET "${out_cs}" package_bytes)
string(JSON cs_sha GET "${out_cs}" sha256)
string(JSON cs_spatial GET "${out_cs}" chunk_counts spatial_mesh)
string(JSON cs_pcm GET "${out_cs}" chunk_counts mono_pcm16)
string(JSON cs_manifest GET "${out_cs}" chunk_counts scene_manifest)
string(JSON cs_other GET "${out_cs}" chunk_counts other)
string(JSON cs_boxes GET "${out_cs}" entity_counts boxes)
string(JSON cs_floors GET "${out_cs}" entity_counts floors)
string(JSON cs_ramps GET "${out_cs}" entity_counts ramps)
string(JSON cs_triggers GET "${out_cs}" entity_counts triggers)
string(JSON cs_waypoints GET "${out_cs}" entity_counts waypoints)
string(JSON cs_tones GET "${out_cs}" entity_counts tones)
if(NOT cs_ver STREQUAL "1" OR
   NOT cs_cmd STREQUAL "cook-scene" OR
   NOT cs_chunks STREQUAL "14" OR
   NOT cs_spatial STREQUAL "11" OR
   NOT cs_pcm STREQUAL "2" OR
   NOT cs_manifest STREQUAL "1" OR
   NOT cs_other STREQUAL "0" OR
   NOT cs_boxes STREQUAL "8" OR
   NOT cs_floors STREQUAL "2" OR
   NOT cs_ramps STREQUAL "1" OR
   NOT cs_triggers STREQUAL "2" OR
   NOT cs_waypoints STREQUAL "4" OR
   NOT cs_tones STREQUAL "2")
    message(FATAL_ERROR "cook-scene manifest mismatch: ${out_cs}")
endif()
string(LENGTH "${cs_sha}" cs_sha_len)
if(NOT cs_sha_len EQUAL 64)
    message(FATAL_ERROR "cook-scene sha256 expected 64 hex chars, got: ${cs_sha}")
endif()

# Verify cooked sample package matches sha256 & package_bytes.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" verify-package "${sample_pkg}"
    RESULT_VARIABLE rc_csv
    OUTPUT_VARIABLE out_csv
    ERROR_VARIABLE err_csv
    TIMEOUT 15
)
normalize_text(out_csv "${out_csv}")
normalize_text(err_csv "${err_csv}")
if(NOT rc_csv STREQUAL "0" OR NOT err_csv STREQUAL "")
    message(FATAL_ERROR "verify-package on sample scene failed (rc=${rc_csv})")
endif()
string(JSON csv_sha GET "${out_csv}" sha256)
string(JSON csv_bytes GET "${out_csv}" package_bytes)
string(JSON csv_chunks GET "${out_csv}" chunk_count)
if(NOT csv_sha STREQUAL "${cs_sha}" OR
   NOT csv_bytes STREQUAL "${cs_bytes}" OR
   NOT csv_chunks STREQUAL "${cs_chunks}")
    message(FATAL_ERROR "verify-package on sample scene mismatch: ${out_csv}")
endif()

# Repeat cook-scene determinism check.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${sample_pkg_repeat}"
    RESULT_VARIABLE rc_csr
    OUTPUT_VARIABLE out_csr
    ERROR_VARIABLE err_csr
    TIMEOUT 15
)
normalize_text(out_csr "${out_csr}")
if(NOT rc_csr STREQUAL "0" OR NOT err_csr STREQUAL "" OR NOT out_csr STREQUAL out_cs)
    message(FATAL_ERROR "repeat cook-scene not deterministic: [${out_csr}] vs [${out_cs}]")
endif()

# Export cooked sample package -> 11 .glb + 2 .wav and validate headers.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${sample_pkg}" --out-dir "${sample_export_dir}"
    RESULT_VARIABLE rc_cse
    OUTPUT_VARIABLE out_cse
    ERROR_VARIABLE err_cse
    TIMEOUT 15
)
normalize_text(out_cse "${out_cse}")
normalize_text(err_cse "${err_cse}")
if(NOT rc_cse STREQUAL "0" OR NOT err_cse STREQUAL "")
    message(FATAL_ERROR "export-package on sample scene failed (rc=${rc_cse}): ${err_cse}")
endif()
assert_no_canary("${out_cse}" "sample export-package stdout")
string(JSON cse_glb GET "${out_cse}" exported_glb)
string(JSON cse_wav GET "${out_cse}" exported_wav)
string(JSON cse_skip GET "${out_cse}" skipped_chunks)
if(NOT cse_glb STREQUAL "11" OR NOT cse_wav STREQUAL "2" OR NOT cse_skip STREQUAL "1")
    message(FATAL_ERROR "sample export-package count mismatch: ${out_cse}")
endif()

set(verify_sample_exports "${OMEGA_TEST_WORK_ROOT}/verify_sample_exports.py")
file(WRITE "${verify_sample_exports}" [=[
import pathlib, struct, sys
out_dir = pathlib.Path(sys.argv[1])
for i in range(11):
    p = out_dir / f"chunk_{i:04d}.glb"
    assert p.is_file(), f"missing {p.name}"
    data = p.read_bytes()
    magic, version, total_len = struct.unpack_from("<4sII", data, 0)
    assert magic == b"glTF" and version == 2 and total_len == len(data), f"bad glb {p.name}"
for i in (11, 12):
    p = out_dir / f"chunk_{i:04d}.wav"
    assert p.is_file(), f"missing {p.name}"
    data = p.read_bytes()
    riff, riff_size, wave = struct.unpack_from("<4sI4s", data, 0)
    assert riff == b"RIFF" and wave == b"WAVE" and riff_size + 8 == len(data), f"bad wav {p.name}"
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_sample_exports}" "${sample_export_dir}"
    RESULT_VARIABLE rc_sv
    OUTPUT_VARIABLE out_sv
    ERROR_VARIABLE err_sv
)
if(NOT rc_sv STREQUAL "0")
    message(FATAL_ERROR "sample export header check failed: ${out_sv}\n${err_sv}")
endif()

# Malformed .ooscene reports 1-based line number & error category (rc=1, empty stdout, no output file).
set(bad_scene "${OMEGA_TEST_WORK_ROOT}/canary_bad_scene.ooscene")
set(bad_scene_pkg "${OMEGA_TEST_WORK_ROOT}/canary_bad_scene_out.oocook")
file(WRITE "${bad_scene}" "OOSCENE1\nfloor ok -1 -1 1 1 0\nbogus_directive canary_token 1 2 3\n")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${bad_scene}" --output "${bad_scene_pkg}"
    RESULT_VARIABLE rc_cs_bad
    OUTPUT_VARIABLE out_cs_bad
    ERROR_VARIABLE err_cs_bad
    TIMEOUT 10
)
if(NOT rc_cs_bad STREQUAL "1" OR NOT out_cs_bad STREQUAL "")
    message(FATAL_ERROR "malformed cook-scene expected rc=1 and empty stdout (got rc=${rc_cs_bad})")
endif()
if(EXISTS "${bad_scene_pkg}")
    message(FATAL_ERROR "malformed cook-scene must not create output package")
endif()
assert_no_canary("${err_cs_bad}" "malformed cook-scene stderr")
string(FIND "${err_cs_bad}" "line 3" has_line3)
string(FIND "${err_cs_bad}" "unknown_directive" has_cat)
if(has_line3 EQUAL -1 OR has_cat EQUAL -1)
    message(FATAL_ERROR "malformed cook-scene stderr missing line 3 / unknown_directive: ${err_cs_bad}")
endif()

# Ancestor junction rejection for cook-scene (input and output).
file(COPY_FILE "${sample_scene}" "${nested_child_target}/canary_nested_scene.ooscene")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${link_out_dir}/canary_nested_existing_child/canary_nested_scene.ooscene" --output "${OMEGA_TEST_WORK_ROOT}/canary_junc_scene_out.oocook"
    RESULT_VARIABLE rc_cs_junc_in
    OUTPUT_VARIABLE out_cs_junc_in
    ERROR_VARIABLE err_cs_junc_in
    TIMEOUT 10
)
if(NOT rc_cs_junc_in STREQUAL "1" OR NOT out_cs_junc_in STREQUAL "")
    message(FATAL_ERROR "cook-scene must reject <junction>/child input with rc=1 (got rc=${rc_cs_junc_in})")
endif()
assert_no_canary("${err_cs_junc_in}" "junction cook-scene input stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${link_out_dir}/canary_nested_existing_child/canary_junc_scene_out.oocook"
    RESULT_VARIABLE rc_cs_junc_out
    OUTPUT_VARIABLE out_cs_junc_out
    ERROR_VARIABLE err_cs_junc_out
    TIMEOUT 10
)
if(NOT rc_cs_junc_out STREQUAL "1" OR NOT out_cs_junc_out STREQUAL "")
    message(FATAL_ERROR "cook-scene must reject <junction>/child output with rc=1 (got rc=${rc_cs_junc_out})")
endif()
assert_no_canary("${err_cs_junc_out}" "junction cook-scene output stderr")

# ---------------------------------------------------------------------------
# 7. inspect-package: valid package inventory + dependency_graph_ok, tampered
#    package fail-closed, '..' traversal rejection, ancestor junction rejection
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" inspect-package "${sample_pkg}"
    RESULT_VARIABLE rc_insp
    OUTPUT_VARIABLE out_insp
    ERROR_VARIABLE err_insp
    TIMEOUT 15
)
normalize_text(out_insp "${out_insp}")
normalize_text(err_insp "${err_insp}")
if(NOT rc_insp STREQUAL "0" OR NOT err_insp STREQUAL "")
    message(FATAL_ERROR "inspect-package failed (rc=${rc_insp}): stdout=[${out_insp}] stderr=[${err_insp}]")
endif()
assert_no_canary("${out_insp}" "inspect-package stdout")
assert_no_canary("${err_insp}" "inspect-package stderr")
string(FIND "${out_insp}" "training_courtyard" leak_insp_name)
if(NOT leak_insp_name EQUAL -1)
    message(FATAL_ERROR "inspect-package stdout leaked source filename: ${out_insp}")
endif()

set(verify_inspect_script "${OMEGA_TEST_WORK_ROOT}/verify_inspect.py")
file(WRITE "${verify_inspect_script}" [=[
import json, sys
doc = json.loads(sys.argv[1])
expected_sha = sys.argv[2]
expected_bytes = int(sys.argv[3])
expected_chunks = int(sys.argv[4])
assert doc["schema_version"] == 1
assert doc["command"] == "inspect-package"
assert doc["package_bytes"] == expected_bytes
assert doc["sha256"] == expected_sha
assert doc["chunk_count"] == expected_chunks == 14
assert doc["dependency_graph_ok"] is True
cc = doc["chunk_counts"]
assert cc["spatial_mesh"] == 11 and cc["mono_pcm16"] == 2 and cc["scene_manifest"] == 1 and cc["other"] == 0
assert sum(cc.values()) == expected_chunks
chunks = doc["chunks"]
assert isinstance(chunks, list) and len(chunks) == expected_chunks
seen = set()
manifest_chunks = []
total_payload = 0
for ch in chunks:
    assert ch["kind"] in ("spatial_mesh", "mono_pcm16", "scene_manifest"), f"unexpected kind {ch}"
    assert isinstance(ch["name"], str) and len(ch["name"]) > 0
    assert isinstance(ch["payload_bytes"], int) and ch["payload_bytes"] > 0
    if ch["kind"] == "scene_manifest":
        manifest_chunks.append(ch)
    key = (ch["kind"], ch["name"])
    assert key not in seen, f"duplicate chunk {key}"
    seen.add(key)
    total_payload += ch["payload_bytes"]
assert len(manifest_chunks) == 1 and manifest_chunks[0]["name"] == "scene/manifest", f"unexpected manifest chunk: {manifest_chunks}"
assert total_payload < expected_bytes, f"payload sum {total_payload} >= package_bytes {expected_bytes}"
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_inspect_script}" "${out_insp}" "${cs_sha}" "${cs_bytes}" "${cs_chunks}"
    RESULT_VARIABLE rc_insp_py
    OUTPUT_VARIABLE out_insp_py
    ERROR_VARIABLE err_insp_py
)
if(NOT rc_insp_py STREQUAL "0")
    message(FATAL_ERROR "inspect-package JSON verification failed: ${out_insp_py}\n${err_insp_py}\nRAW:\n${out_insp}")
endif()

# Tampered 1-bit flipped package fails closed with empty stdout.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" inspect-package "${corrupt_pkg}"
    RESULT_VARIABLE rc_insp_bad
    OUTPUT_VARIABLE out_insp_bad
    ERROR_VARIABLE err_insp_bad
    TIMEOUT 10
)
if(NOT rc_insp_bad STREQUAL "2" OR NOT out_insp_bad STREQUAL "")
    message(FATAL_ERROR "inspect-package must reject tampered package with rc=2 and empty stdout (got rc=${rc_insp_bad})")
endif()
assert_no_canary("${err_insp_bad}" "tampered inspect-package stderr")

# '..' traversal path fails closed with rc=1 and empty stdout.
set(traversal_sub "${OMEGA_TEST_WORK_ROOT}/canary_sub_dir")
file(MAKE_DIRECTORY "${traversal_sub}")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" inspect-package "${traversal_sub}/../canary_sample_scene.oocook"
    RESULT_VARIABLE rc_insp_trav
    OUTPUT_VARIABLE out_insp_trav
    ERROR_VARIABLE err_insp_trav
    TIMEOUT 10
)
if(NOT rc_insp_trav STREQUAL "1" OR NOT out_insp_trav STREQUAL "")
    message(FATAL_ERROR "inspect-package must reject '..' traversal with rc=1 and empty stdout (got rc=${rc_insp_trav})")
endif()
assert_no_canary("${err_insp_trav}" "traversal inspect-package stderr")

# Ancestor junction fails closed with rc=1 and empty stdout.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" inspect-package "${link_out_dir}/canary_nested_existing_child/canary_nested_pkg.oocook"
    RESULT_VARIABLE rc_insp_junc
    OUTPUT_VARIABLE out_insp_junc
    ERROR_VARIABLE err_insp_junc
    TIMEOUT 10
)
if(NOT rc_insp_junc STREQUAL "1" OR NOT out_insp_junc STREQUAL "")
    message(FATAL_ERROR "inspect-package must reject <junction>/child with rc=1 and empty stdout (got rc=${rc_insp_junc})")
endif()
assert_no_canary("${err_insp_junc}" "junction inspect-package stderr")

# ---------------------------------------------------------------------------
# 8. cook-scene --export-glb: combined textured glTF 2.0 .glb export +
#    validation, determinism, '..' traversal & junction fail-closed checks
# ---------------------------------------------------------------------------
set(sample_glb_pkg "${OMEGA_TEST_WORK_ROOT}/canary_scene_with_glb.oocook")
set(sample_glb_out "${OMEGA_TEST_WORK_ROOT}/canary_scene_with_glb.glb")
set(sample_glb_pkg_rep "${OMEGA_TEST_WORK_ROOT}/canary_scene_with_glb_rep.oocook")
set(sample_glb_out_rep "${OMEGA_TEST_WORK_ROOT}/canary_scene_with_glb_rep.glb")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${sample_glb_pkg}" --export-glb "${sample_glb_out}"
    RESULT_VARIABLE rc_csg
    OUTPUT_VARIABLE out_csg
    ERROR_VARIABLE err_csg
    TIMEOUT 15
)
normalize_text(out_csg "${out_csg}")
normalize_text(err_csg "${err_csg}")
if(NOT rc_csg STREQUAL "0" OR NOT err_csg STREQUAL "")
    message(FATAL_ERROR "cook-scene --export-glb failed (rc=${rc_csg}): stdout=[${out_csg}] stderr=[${err_csg}]")
endif()
assert_no_canary("${out_csg}" "cook-scene --export-glb stdout")
assert_no_canary("${err_csg}" "cook-scene --export-glb stderr")
string(FIND "${out_csg}" "training_courtyard" leak_csg_name)
if(NOT leak_csg_name EQUAL -1)
    message(FATAL_ERROR "cook-scene --export-glb stdout leaked source filename: ${out_csg}")
endif()

set(verify_scene_glb_script "${OMEGA_TEST_WORK_ROOT}/verify_scene_glb.py")
file(WRITE "${verify_scene_glb_script}" [=[
import json, pathlib, struct, sys
doc = json.loads(sys.argv[1])
glb_path = pathlib.Path(sys.argv[2])
expected_sha = sys.argv[3]
expected_pkg_bytes = int(sys.argv[4])

assert doc["schema_version"] == 1
assert doc["command"] == "cook-scene"
assert doc["sha256"] == expected_sha
assert doc["package_bytes"] == expected_pkg_bytes
assert isinstance(doc.get("glb_bytes"), int) and doc["glb_bytes"] > 100

data = glb_path.read_bytes()
assert len(data) == doc["glb_bytes"], f"glb_bytes mismatch: {len(data)} vs {doc['glb_bytes']}"
magic, version, total_len = struct.unpack_from("<4sII", data, 0)
assert magic == b"glTF" and version == 2 and total_len == len(data)

json_len, json_type = struct.unpack_from("<II", data, 12)
assert json_type == 0x4E4F534A
gltf = json.loads(data[20:20 + json_len].decode("utf-8"))
assert gltf["asset"]["version"] == "2.0"
attrs = gltf["meshes"][0]["primitives"][0]["attributes"]
assert "POSITION" in attrs and "TEXCOORD_0" in attrs
assert len(gltf.get("images", [])) == 1 and gltf["images"][0]["mimeType"] == "image/png"
assert len(gltf.get("materials", [])) == 1
assert '"uri"' not in data[20:20 + json_len].decode("utf-8")

bin_off = 20 + json_len
bin_len, bin_type = struct.unpack_from("<II", data, bin_off)
assert bin_type == 0x004E4942
bin_payload = data[bin_off + 8:bin_off + 8 + bin_len]
img_bv = gltf["bufferViews"][gltf["images"][0]["bufferView"]]
png_off = img_bv.get("byteOffset", 0)
png_bytes = bin_payload[png_off:png_off + img_bv["byteLength"]]
assert png_bytes[:8] == b"\x89PNG\r\n\x1a\n", "missing PNG signature in embedded GLB image"
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_scene_glb_script}" "${out_csg}" "${sample_glb_out}" "${cs_sha}" "${cs_bytes}"
    RESULT_VARIABLE rc_csg_py
    OUTPUT_VARIABLE out_csg_py
    ERROR_VARIABLE err_csg_py
)
if(NOT rc_csg_py STREQUAL "0")
    message(FATAL_ERROR "cook-scene --export-glb validation failed: ${out_csg_py}\n${err_csg_py}")
endif()

# Repeat determinism check for cook-scene --export-glb.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${sample_glb_pkg_rep}" --export-glb "${sample_glb_out_rep}"
    RESULT_VARIABLE rc_csg_rep
    OUTPUT_VARIABLE out_csg_rep
    ERROR_VARIABLE err_csg_rep
    TIMEOUT 15
)
normalize_text(out_csg_rep "${out_csg_rep}")
if(NOT rc_csg_rep STREQUAL "0" OR NOT err_csg_rep STREQUAL "" OR NOT out_csg_rep STREQUAL out_csg)
    message(FATAL_ERROR "repeat cook-scene --export-glb not deterministic")
endif()
file(SHA256 "${sample_glb_out}" glb_sha_1)
file(SHA256 "${sample_glb_out_rep}" glb_sha_2)
if(NOT glb_sha_1 STREQUAL glb_sha_2)
    message(FATAL_ERROR "repeat cook-scene --export-glb produced non-identical GLB bytes")
endif()

# Reject '..' traversal on --export-glb without writing either .oocook or .glb.
set(bad_glb_pkg "${OMEGA_TEST_WORK_ROOT}/canary_should_not_exist.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${bad_glb_pkg}" --export-glb "${traversal_sub}/../canary_escape.glb"
    RESULT_VARIABLE rc_glb_trav
    OUTPUT_VARIABLE out_glb_trav
    ERROR_VARIABLE err_glb_trav
    TIMEOUT 10
)
if(NOT rc_glb_trav STREQUAL "1" OR NOT out_glb_trav STREQUAL "")
    message(FATAL_ERROR "cook-scene --export-glb must reject '..' traversal with rc=1 (got rc=${rc_glb_trav})")
endif()
if(EXISTS "${bad_glb_pkg}" OR EXISTS "${OMEGA_TEST_WORK_ROOT}/canary_escape.glb")
    message(FATAL_ERROR "failed cook-scene --export-glb traversal must not write any files")
endif()
assert_no_canary("${err_glb_trav}" "traversal cook-scene --export-glb stderr")

# Reject ancestor junction on --export-glb without writing either .oocook or .glb.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${bad_glb_pkg}" --export-glb "${link_out_dir}/canary_nested_existing_child/canary_junc.glb"
    RESULT_VARIABLE rc_glb_junc
    OUTPUT_VARIABLE out_glb_junc
    ERROR_VARIABLE err_glb_junc
    TIMEOUT 10
)
if(NOT rc_glb_junc STREQUAL "1" OR NOT out_glb_junc STREQUAL "")
    message(FATAL_ERROR "cook-scene --export-glb must reject <junction>/child with rc=1 (got rc=${rc_glb_junc})")
endif()
if(EXISTS "${bad_glb_pkg}")
    message(FATAL_ERROR "failed cook-scene --export-glb junction must not write .oocook")
endif()
assert_no_canary("${err_glb_junc}" "junction cook-scene --export-glb stderr")

# Reject identical --output and --export-glb paths (and case-folded collision on Windows).
set(collide_pkg "${OMEGA_TEST_WORK_ROOT}/canary_Collide_Out.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${collide_pkg}" --export-glb "${collide_pkg}"
    RESULT_VARIABLE rc_glb_same
    OUTPUT_VARIABLE out_glb_same
    ERROR_VARIABLE err_glb_same
    TIMEOUT 10
)
if(NOT rc_glb_same STREQUAL "64" OR NOT out_glb_same STREQUAL "")
    message(FATAL_ERROR "cook-scene must reject identical --output and --export-glb with rc=64 (got rc=${rc_glb_same})")
endif()
if(EXISTS "${collide_pkg}")
    message(FATAL_ERROR "rejected colliding --output/--export-glb must not create output file")
endif()
assert_no_canary("${err_glb_same}" "colliding cook-scene stderr")

if(WIN32)
    set(collide_pkg_lower "${OMEGA_TEST_WORK_ROOT}/canary_collide_out.oocook")
    execute_process(
        COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-scene "${sample_scene}" --output "${collide_pkg}" --export-glb "${collide_pkg_lower}"
        RESULT_VARIABLE rc_glb_case
        OUTPUT_VARIABLE out_glb_case
        ERROR_VARIABLE err_glb_case
        TIMEOUT 10
    )
    if(NOT rc_glb_case STREQUAL "64" OR NOT out_glb_case STREQUAL "")
        message(FATAL_ERROR "cook-scene on Windows must reject case-colliding --output/--export-glb with rc=64 (got rc=${rc_glb_case})")
    endif()
    if(EXISTS "${collide_pkg}" OR EXISTS "${collide_pkg_lower}")
        message(FATAL_ERROR "rejected case-colliding --output/--export-glb must not create output file")
    endif()
    assert_no_canary("${err_glb_case}" "case-colliding cook-scene stderr")
endif()

# ---------------------------------------------------------------------------
# 9. AnimationClip (CookedChunkKind=6) inspect-package, verify-package, and
#    export-package explicit chunk handling
# ---------------------------------------------------------------------------
set(anim_pkg "${OMEGA_TEST_WORK_ROOT}/canary_anim_clip.oocook")
set(anim_export_dir "${OMEGA_TEST_WORK_ROOT}/canary_anim_export")
set(make_anim_pkg_script "${OMEGA_TEST_WORK_ROOT}/make_anim_pkg.py")
file(WRITE "${make_anim_pkg_script}" [=[
import hashlib, pathlib, struct, sys

out_path = pathlib.Path(sys.argv[1])
clip_name = b"idle"
key = b"anim/idle_clip"

payload = bytearray()
payload += struct.pack("<I", len(clip_name)) + clip_name
payload += struct.pack("<fBII", 1.0, 1, 2, 1)
payload += struct.pack("<II", 0, 2)
payload += struct.pack("<f3f4f3f", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0)
payload += struct.pack("<f3f4f3f", 1.0, 0.0, 0.5, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 1.0)

directory = struct.pack("<BI", 6, len(key)) + key + struct.pack("<QQ", 0, len(payload))
body = bytes(directory) + bytes(payload)
header_prefix = b"OOCOOK01" + struct.pack("<IIII", 1, 0, 1, 0)
digest = hashlib.sha256(header_prefix + body).digest()
out_path.write_bytes(header_prefix + digest + body)
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${make_anim_pkg_script}" "${anim_pkg}"
    RESULT_VARIABLE rc_anim_gen
)
if(NOT rc_anim_gen STREQUAL "0")
    message(FATAL_ERROR "failed to synthesize AnimationClip OOCOOK01 fixture")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" inspect-package "${anim_pkg}"
    RESULT_VARIABLE rc_anim_insp
    OUTPUT_VARIABLE out_anim_insp
    ERROR_VARIABLE err_anim_insp
    TIMEOUT 10
)
normalize_text(out_anim_insp "${out_anim_insp}")
normalize_text(err_anim_insp "${err_anim_insp}")
if(NOT rc_anim_insp STREQUAL "0" OR NOT err_anim_insp STREQUAL "")
    message(FATAL_ERROR "inspect-package on AnimationClip package failed (rc=${rc_anim_insp}): stdout=[${out_anim_insp}] stderr=[${err_anim_insp}]")
endif()
assert_no_canary("${out_anim_insp}" "AnimationClip inspect-package stdout")

set(verify_anim_script "${OMEGA_TEST_WORK_ROOT}/verify_anim_inspect.py")
file(WRITE "${verify_anim_script}" [=[
import json, sys
doc = json.loads(sys.argv[1])
assert doc["command"] == "inspect-package"
assert doc["chunk_count"] == 1
assert doc["dependency_graph_ok"] is True
cc = doc["chunk_counts"]
assert cc["animation_clip"] == 1 and cc["other"] == 0 and cc["spatial_mesh"] == 0
assert len(doc["chunks"]) == 1
ch = doc["chunks"][0]
assert ch["kind"] == "animation_clip" and ch["name"] == "anim/idle_clip" and ch["payload_bytes"] == 117
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_anim_script}" "${out_anim_insp}"
    RESULT_VARIABLE rc_anim_py
    OUTPUT_VARIABLE out_anim_py
    ERROR_VARIABLE err_anim_py
)
if(NOT rc_anim_py STREQUAL "0")
    message(FATAL_ERROR "AnimationClip inspect-package verification failed: ${out_anim_py}\n${err_anim_py}\nRAW:\n${out_anim_insp}")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" verify-package "${anim_pkg}"
    RESULT_VARIABLE rc_anim_ver
    OUTPUT_VARIABLE out_anim_ver
    ERROR_VARIABLE err_anim_ver
    TIMEOUT 10
)
normalize_text(out_anim_ver "${out_anim_ver}")
if(NOT rc_anim_ver STREQUAL "0" OR NOT err_anim_ver STREQUAL "")
    message(FATAL_ERROR "verify-package on AnimationClip package failed (rc=${rc_anim_ver}): ${err_anim_ver}")
endif()
string(JSON anim_ver_cnt GET "${out_anim_ver}" chunk_counts animation_clip)
string(JSON anim_ver_other GET "${out_anim_ver}" chunk_counts other)
if(NOT anim_ver_cnt STREQUAL "1" OR NOT anim_ver_other STREQUAL "0")
    message(FATAL_ERROR "verify-package AnimationClip count mismatch: ${out_anim_ver}")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${anim_pkg}" --out-dir "${anim_export_dir}"
    RESULT_VARIABLE rc_anim_exp
    OUTPUT_VARIABLE out_anim_exp
    ERROR_VARIABLE err_anim_exp
    TIMEOUT 10
)
normalize_text(out_anim_exp "${out_anim_exp}")
if(NOT rc_anim_exp STREQUAL "0" OR NOT err_anim_exp STREQUAL "")
    message(FATAL_ERROR "export-package on AnimationClip package failed (rc=${rc_anim_exp}): ${err_anim_exp}")
endif()
string(JSON anim_exp_glb GET "${out_anim_exp}" exported_glb)
string(JSON anim_exp_wav GET "${out_anim_exp}" exported_wav)
string(JSON anim_exp_skip GET "${out_anim_exp}" skipped_chunks)
if(NOT anim_exp_glb STREQUAL "0" OR NOT anim_exp_wav STREQUAL "0" OR NOT anim_exp_skip STREQUAL "1")
    message(FATAL_ERROR "export-package AnimationClip summary mismatch: ${out_anim_exp}")
endif()

# ---------------------------------------------------------------------------
# 10. cook-glb & cook-tree .glb closed-loop DCC pipeline:
#     cook-scene --export-glb -> cook-glb -> verify-package -> inspect-package
#     -> export-package + cook-tree with .glb + negative security/malformed tests
# ---------------------------------------------------------------------------
set(dcc_glb_in "${OMEGA_TEST_WORK_ROOT}/dcc_prop_mesh.glb")
file(COPY_FILE "${sample_glb_out}" "${dcc_glb_in}")
set(glb_cooked_pkg "${OMEGA_TEST_WORK_ROOT}/canary_glb_cooked.oocook")
set(glb_cooked_pkg_rep "${OMEGA_TEST_WORK_ROOT}/canary_glb_cooked_rep.oocook")
set(glb_loop_export_dir "${OMEGA_TEST_WORK_ROOT}/canary_glb_loop_export")

# Cook the exported scene GLB back into an OOCOOK01 package.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${dcc_glb_in}" --output "${glb_cooked_pkg}"
    RESULT_VARIABLE rc_cg
    OUTPUT_VARIABLE out_cg
    ERROR_VARIABLE err_cg
    TIMEOUT 15
)
normalize_text(out_cg "${out_cg}")
normalize_text(err_cg "${err_cg}")
if(NOT rc_cg STREQUAL "0" OR NOT err_cg STREQUAL "")
    message(FATAL_ERROR "cook-glb failed (rc=${rc_cg}): stdout=[${out_cg}] stderr=[${err_cg}]")
endif()
assert_no_canary("${out_cg}" "cook-glb stdout")
assert_no_canary("${err_cg}" "cook-glb stderr")
string(FIND "${out_cg}" "dcc_prop_mesh" leak_cg_name)
if(NOT leak_cg_name EQUAL -1)
    message(FATAL_ERROR "cook-glb stdout leaked input filename: ${out_cg}")
endif()

string(JSON cg_ver GET "${out_cg}" schema_version)
string(JSON cg_cmd GET "${out_cg}" command)
string(JSON cg_chunks GET "${out_cg}" chunk_count)
string(JSON cg_bytes GET "${out_cg}" package_bytes)
string(JSON cg_sha GET "${out_cg}" sha256)
string(JSON cg_verts GET "${out_cg}" vertex_count)
string(JSON cg_tris GET "${out_cg}" triangle_count)
string(JSON cg_prims GET "${out_cg}" primitives)
string(JSON cg_mats_cooked GET "${out_cg}" materials_cooked)
string(JSON cg_texs_cooked GET "${out_cg}" textures_cooked)
string(JSON cg_spatial GET "${out_cg}" chunk_counts spatial_mesh)
string(JSON cg_matcat GET "${out_cg}" chunk_counts material_catalog)
string(JSON cg_texstor GET "${out_cg}" chunk_counts texture_storage)
if(NOT cg_ver STREQUAL "1" OR
   NOT cg_cmd STREQUAL "cook-glb" OR
   NOT cg_chunks STREQUAL "3" OR
   NOT cg_spatial STREQUAL "1" OR
   NOT cg_matcat STREQUAL "1" OR
   NOT cg_texstor STREQUAL "1" OR
   NOT cg_prims STREQUAL "1" OR
   NOT cg_mats_cooked STREQUAL "1" OR
   NOT cg_texs_cooked STREQUAL "1" OR
   cg_verts LESS 3 OR
   cg_tris LESS 1)
    message(FATAL_ERROR "cook-glb manifest mismatch: ${out_cg}")
endif()
string(LENGTH "${cg_sha}" cg_sha_len)
if(NOT cg_sha_len EQUAL 64)
    message(FATAL_ERROR "cook-glb expected 64-char sha256, got: ${cg_sha}")
endif()

# Repeat cook-glb determinism check.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${dcc_glb_in}" --output "${glb_cooked_pkg_rep}"
    RESULT_VARIABLE rc_cg_rep
    OUTPUT_VARIABLE out_cg_rep
    ERROR_VARIABLE err_cg_rep
    TIMEOUT 15
)
normalize_text(out_cg_rep "${out_cg_rep}")
if(NOT rc_cg_rep STREQUAL "0" OR NOT err_cg_rep STREQUAL "" OR NOT out_cg_rep STREQUAL out_cg)
    message(FATAL_ERROR "repeat cook-glb not deterministic: [${out_cg_rep}] vs [${out_cg}]")
endif()

# verify-package on cook-glb output.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" verify-package "${glb_cooked_pkg}"
    RESULT_VARIABLE rc_cg_ver
    OUTPUT_VARIABLE out_cg_ver
    ERROR_VARIABLE err_cg_ver
    TIMEOUT 15
)
normalize_text(out_cg_ver "${out_cg_ver}")
if(NOT rc_cg_ver STREQUAL "0" OR NOT err_cg_ver STREQUAL "")
    message(FATAL_ERROR "verify-package on cook-glb output failed (rc=${rc_cg_ver}): ${err_cg_ver}")
endif()
assert_no_canary("${out_cg_ver}" "cook-glb verify-package stdout")
string(JSON cgv_sha GET "${out_cg_ver}" sha256)
string(JSON cgv_bytes GET "${out_cg_ver}" package_bytes)
string(JSON cgv_chunks GET "${out_cg_ver}" chunk_count)
string(JSON cgv_spatial GET "${out_cg_ver}" chunk_counts spatial_mesh)
string(JSON cgv_matcat GET "${out_cg_ver}" chunk_counts material_catalog)
string(JSON cgv_texstor GET "${out_cg_ver}" chunk_counts texture_storage)
if(NOT cgv_sha STREQUAL "${cg_sha}" OR
   NOT cgv_bytes STREQUAL "${cg_bytes}" OR
   NOT cgv_chunks STREQUAL "3" OR
   NOT cgv_spatial STREQUAL "1" OR
   NOT cgv_matcat STREQUAL "1" OR
   NOT cgv_texstor STREQUAL "1")
    message(FATAL_ERROR "verify-package on cook-glb output mismatch: ${out_cg_ver}")
endif()

# inspect-package on cook-glb output confirms canonical SpatialMesh + MaterialCatalog + TextureStorage chunks.
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" inspect-package "${glb_cooked_pkg}"
    RESULT_VARIABLE rc_cg_insp
    OUTPUT_VARIABLE out_cg_insp
    ERROR_VARIABLE err_cg_insp
    TIMEOUT 15
)
normalize_text(out_cg_insp "${out_cg_insp}")
if(NOT rc_cg_insp STREQUAL "0" OR NOT err_cg_insp STREQUAL "")
    message(FATAL_ERROR "inspect-package on cook-glb output failed (rc=${rc_cg_insp}): ${err_cg_insp}")
endif()
assert_no_canary("${out_cg_insp}" "cook-glb inspect-package stdout")
set(verify_glb_inspect "${OMEGA_TEST_WORK_ROOT}/verify_glb_inspect.py")
file(WRITE "${verify_glb_inspect}" [=[
import json, sys
doc = json.loads(sys.argv[1])
assert doc["command"] == "inspect-package"
assert doc["chunk_count"] == 3
assert doc["dependency_graph_ok"] is True
cc = doc["chunk_counts"]
assert cc["spatial_mesh"] == 1 and cc["material_catalog"] == 1 and cc["texture_storage"] == 1
assert len(doc["chunks"]) == 3
by_kind = {ch["kind"]: ch for ch in doc["chunks"]}
assert by_kind["spatial_mesh"]["name"] == "glb/mesh/dcc_prop_mesh" and by_kind["spatial_mesh"]["payload_bytes"] > 0
assert by_kind["material_catalog"]["name"] == "glb/materials" and by_kind["material_catalog"]["payload_bytes"] > 0
assert by_kind["texture_storage"]["name"] == "glb/texture_0" and by_kind["texture_storage"]["payload_bytes"] >= 16 * 16 * 4
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_glb_inspect}" "${out_cg_insp}"
    RESULT_VARIABLE rc_cgi_py
    OUTPUT_VARIABLE out_cgi_py
    ERROR_VARIABLE err_cgi_py
)
if(NOT rc_cgi_py STREQUAL "0")
    message(FATAL_ERROR "cook-glb inspect-package check failed: ${out_cgi_py}\n${err_cgi_py}\nRAW:\n${out_cg_insp}")
endif()

# export-package closes the loop back to a valid glTF 2.0 .glb (skipping MaterialCatalog + TextureStorage).
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${glb_cooked_pkg}" --out-dir "${glb_loop_export_dir}"
    RESULT_VARIABLE rc_cg_exp
    OUTPUT_VARIABLE out_cg_exp
    ERROR_VARIABLE err_cg_exp
    TIMEOUT 15
)
normalize_text(out_cg_exp "${out_cg_exp}")
if(NOT rc_cg_exp STREQUAL "0" OR NOT err_cg_exp STREQUAL "")
    message(FATAL_ERROR "export-package on cook-glb output failed (rc=${rc_cg_exp}): ${err_cg_exp}")
endif()
string(JSON cge_glb GET "${out_cg_exp}" exported_glb)
string(JSON cge_wav GET "${out_cg_exp}" exported_wav)
string(JSON cge_skip GET "${out_cg_exp}" skipped_chunks)
if(NOT cge_glb STREQUAL "1" OR NOT cge_wav STREQUAL "0" OR NOT cge_skip STREQUAL "2")
    message(FATAL_ERROR "export-package on cook-glb output mismatch: ${out_cg_exp}")
endif()
if(NOT EXISTS "${glb_loop_export_dir}/chunk_0000.glb")
    message(FATAL_ERROR "export-package on cook-glb output did not write chunk_0000.glb")
endif()

# Re-cooking the untextured exported chunk_0000.glb emits 1 SpatialMesh chunk and 0 materials/textures.
set(untex_glb_pkg "${OMEGA_TEST_WORK_ROOT}/canary_untex_glb.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${glb_loop_export_dir}/chunk_0000.glb" --output "${untex_glb_pkg}"
    RESULT_VARIABLE rc_cg_untex
    OUTPUT_VARIABLE out_cg_untex
    ERROR_VARIABLE err_cg_untex
    TIMEOUT 15
)
normalize_text(out_cg_untex "${out_cg_untex}")
if(NOT rc_cg_untex STREQUAL "0" OR NOT err_cg_untex STREQUAL "")
    message(FATAL_ERROR "cook-glb on untextured exported GLB failed (rc=${rc_cg_untex}): ${err_cg_untex}")
endif()
assert_no_canary("${out_cg_untex}" "untextured cook-glb stdout")
string(JSON cgu_chunks GET "${out_cg_untex}" chunk_count)
string(JSON cgu_prims GET "${out_cg_untex}" primitives)
string(JSON cgu_mats GET "${out_cg_untex}" materials_cooked)
string(JSON cgu_texs GET "${out_cg_untex}" textures_cooked)
if(NOT cgu_chunks STREQUAL "1" OR NOT cgu_prims STREQUAL "1" OR NOT cgu_mats STREQUAL "0" OR NOT cgu_texs STREQUAL "0")
    message(FATAL_ERROR "untextured cook-glb manifest mismatch: ${out_cg_untex}")
endif()

# Synthetic multi-primitive textured GLB (2 meshes, 3 primitives, 4x4 stored-block PNG + material):
# verify cook-glb, verify-package, and inspect-package with zero canary leakage.
set(multi_tex_glb "${OMEGA_TEST_WORK_ROOT}/multi_prim_textured.glb")
set(multi_tex_pkg "${OMEGA_TEST_WORK_ROOT}/canary_multi_tex.oocook")
set(make_multi_tex_glb "${OMEGA_TEST_WORK_ROOT}/make_multi_tex_glb.py")
file(WRITE "${make_multi_tex_glb}" [=[
import json, pathlib, struct, sys, zlib

out_path = pathlib.Path(sys.argv[1])

def png_chunk(tag: bytes, payload: bytes) -> bytes:
    crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

w, h = 4, 4
ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
scanlines = bytearray()
for y in range(h):
    scanlines.append(0)  # filter type 0 (None)
    for x in range(w):
        shade = 220 if ((x + y) % 2 == 0) else 60
        scanlines.extend((shade, shade, 240, 255))
adler = zlib.adler32(scanlines) & 0xFFFFFFFF
zlib_stream = (
    b"\x78\x01"
    + struct.pack("<BHH", 1, len(scanlines), (~len(scanlines)) & 0xFFFF)
    + bytes(scanlines)
    + struct.pack(">I", adler)
)
png_bytes = (
    b"\x89PNG\r\n\x1a\n"
    + png_chunk(b"IHDR", ihdr)
    + png_chunk(b"IDAT", zlib_stream)
    + png_chunk(b"IEND", b"")
)

bin_buf = bytearray()
# Prim 0: 3 verts (36B at 0), 3 uvs (24B at 36), 3 u16 indices (6B at 60) + 2B pad -> 68
bin_buf += struct.pack("<9f", 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0)
bin_buf += struct.pack("<6f", 0.0, 0.0, 1.0, 0.0, 0.0, 1.0)
bin_buf += struct.pack("<3H", 0, 1, 2) + b"\x00\x00"
# Prim 1: 3 verts (36B at 68), 3 uvs (24B at 104), 3 u16 indices (6B at 128) + 2B pad -> 136
bin_buf += struct.pack("<9f", 2.0, 0.0, 0.0, 3.0, 0.0, 0.0, 2.0, 1.0, 0.0)
bin_buf += struct.pack("<6f", 0.0, 0.0, 1.0, 0.0, 0.0, 1.0)
bin_buf += struct.pack("<3H", 0, 1, 2) + b"\x00\x00"
# Prim 2: 3 verts (36B at 136), 3 uvs (24B at 172), 3 u32 indices (12B at 196) -> 208
bin_buf += struct.pack("<9f", 0.0, 2.0, 0.0, 1.0, 2.0, 1.0, 0.0, 3.0, 1.0)
bin_buf += struct.pack("<6f", 0.0, 0.0, 1.0, 0.0, 0.0, 1.0)
bin_buf += struct.pack("<3I", 0, 1, 2)
png_offset = len(bin_buf)
assert png_offset == 208
bin_buf += png_bytes
unpadded_bin_len = len(bin_buf)
while len(bin_buf) % 4 != 0:
    bin_buf.append(0)

gltf = {
    "asset": {"version": "2.0"},
    "meshes": [
        {
            "primitives": [
                {"attributes": {"POSITION": 0, "TEXCOORD_0": 1}, "indices": 2, "material": 0, "mode": 4},
                {"attributes": {"POSITION": 3, "TEXCOORD_0": 4}, "indices": 5, "material": 0, "mode": 4},
            ]
        },
        {
            "primitives": [
                {"attributes": {"POSITION": 6, "TEXCOORD_0": 7}, "indices": 8, "material": 0, "mode": 4},
            ]
        },
    ],
    "materials": [
        {
            "name": "canary_secret_material_path",
            "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
        }
    ],
    "textures": [{"source": 0}],
    "images": [{"bufferView": 9, "mimeType": "image/png"}],
    "buffers": [{"byteLength": unpadded_bin_len}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962},
        {"buffer": 0, "byteOffset": 36, "byteLength": 24, "target": 34962},
        {"buffer": 0, "byteOffset": 60, "byteLength": 6, "target": 34963},
        {"buffer": 0, "byteOffset": 68, "byteLength": 36, "target": 34962},
        {"buffer": 0, "byteOffset": 104, "byteLength": 24, "target": 34962},
        {"buffer": 0, "byteOffset": 128, "byteLength": 6, "target": 34963},
        {"buffer": 0, "byteOffset": 136, "byteLength": 36, "target": 34962},
        {"buffer": 0, "byteOffset": 172, "byteLength": 24, "target": 34962},
        {"buffer": 0, "byteOffset": 196, "byteLength": 12, "target": 34963},
        {"buffer": 0, "byteOffset": png_offset, "byteLength": len(png_bytes)},
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC2"},
        {"bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 3, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC2"},
        {"bufferView": 5, "componentType": 5123, "count": 3, "type": "SCALAR"},
        {"bufferView": 6, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 7, "componentType": 5126, "count": 3, "type": "VEC2"},
        {"bufferView": 8, "componentType": 5125, "count": 3, "type": "SCALAR"},
    ],
}
json_bytes = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
while len(json_bytes) % 4 != 0:
    json_bytes += b" "
total_len = 12 + 8 + len(json_bytes) + 8 + len(bin_buf)
glb = (
    struct.pack("<4sII", b"glTF", 2, total_len)
    + struct.pack("<II", len(json_bytes), 0x4E4F534A)
    + json_bytes
    + struct.pack("<II", len(bin_buf), 0x004E4942)
    + bytes(bin_buf)
)
out_path.write_bytes(glb)
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${make_multi_tex_glb}" "${multi_tex_glb}"
    RESULT_VARIABLE rc_mt_gen
    OUTPUT_VARIABLE out_mt_gen
    ERROR_VARIABLE err_mt_gen
)
if(NOT rc_mt_gen STREQUAL "0")
    message(FATAL_ERROR "failed to synthesize multi-primitive textured GLB: ${out_mt_gen}\n${err_mt_gen}")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${multi_tex_glb}" --output "${multi_tex_pkg}"
    RESULT_VARIABLE rc_mt_cook
    OUTPUT_VARIABLE out_mt_cook
    ERROR_VARIABLE err_mt_cook
    TIMEOUT 15
)
normalize_text(out_mt_cook "${out_mt_cook}")
normalize_text(err_mt_cook "${err_mt_cook}")
if(NOT rc_mt_cook STREQUAL "0" OR NOT err_mt_cook STREQUAL "")
    message(FATAL_ERROR "cook-glb on multi-primitive textured GLB failed (rc=${rc_mt_cook}): stdout=[${out_mt_cook}] stderr=[${err_mt_cook}]")
endif()
assert_no_canary("${out_mt_cook}" "multi-prim textured cook-glb stdout")
assert_no_canary("${err_mt_cook}" "multi-prim textured cook-glb stderr")
string(FIND "${out_mt_cook}" "multi_prim_textured" leak_mt_name)
if(NOT leak_mt_name EQUAL -1)
    message(FATAL_ERROR "multi-prim textured cook-glb stdout leaked input filename: ${out_mt_cook}")
endif()

string(JSON mt_chunks GET "${out_mt_cook}" chunk_count)
string(JSON mt_verts GET "${out_mt_cook}" vertex_count)
string(JSON mt_tris GET "${out_mt_cook}" triangle_count)
string(JSON mt_prims GET "${out_mt_cook}" primitives)
string(JSON mt_mats GET "${out_mt_cook}" materials_cooked)
string(JSON mt_texs GET "${out_mt_cook}" textures_cooked)
string(JSON mt_sha GET "${out_mt_cook}" sha256)
string(JSON mt_bytes GET "${out_mt_cook}" package_bytes)
string(JSON mt_sp GET "${out_mt_cook}" chunk_counts spatial_mesh)
string(JSON mt_mc GET "${out_mt_cook}" chunk_counts material_catalog)
string(JSON mt_tx GET "${out_mt_cook}" chunk_counts texture_storage)
if(NOT mt_chunks STREQUAL "3" OR
   NOT mt_verts STREQUAL "9" OR
   NOT mt_tris STREQUAL "3" OR
   NOT mt_prims STREQUAL "3" OR
   NOT mt_mats STREQUAL "1" OR
   NOT mt_texs STREQUAL "1" OR
   NOT mt_sp STREQUAL "1" OR
   NOT mt_mc STREQUAL "1" OR
   NOT mt_tx STREQUAL "1")
    message(FATAL_ERROR "multi-prim textured cook-glb manifest mismatch: ${out_mt_cook}")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" verify-package "${multi_tex_pkg}"
    RESULT_VARIABLE rc_mt_ver
    OUTPUT_VARIABLE out_mt_ver
    ERROR_VARIABLE err_mt_ver
    TIMEOUT 15
)
normalize_text(out_mt_ver "${out_mt_ver}")
if(NOT rc_mt_ver STREQUAL "0" OR NOT err_mt_ver STREQUAL "")
    message(FATAL_ERROR "verify-package on multi-prim textured GLB pkg failed (rc=${rc_mt_ver}): ${err_mt_ver}")
endif()
assert_no_canary("${out_mt_ver}" "multi-prim textured verify-package stdout")
string(JSON mtv_sha GET "${out_mt_ver}" sha256)
string(JSON mtv_bytes GET "${out_mt_ver}" package_bytes)
string(JSON mtv_chunks GET "${out_mt_ver}" chunk_count)
if(NOT mtv_sha STREQUAL "${mt_sha}" OR NOT mtv_bytes STREQUAL "${mt_bytes}" OR NOT mtv_chunks STREQUAL "3")
    message(FATAL_ERROR "verify-package on multi-prim textured GLB pkg mismatch: ${out_mt_ver}")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" inspect-package "${multi_tex_pkg}"
    RESULT_VARIABLE rc_mt_insp
    OUTPUT_VARIABLE out_mt_insp
    ERROR_VARIABLE err_mt_insp
    TIMEOUT 15
)
normalize_text(out_mt_insp "${out_mt_insp}")
if(NOT rc_mt_insp STREQUAL "0" OR NOT err_mt_insp STREQUAL "")
    message(FATAL_ERROR "inspect-package on multi-prim textured GLB pkg failed (rc=${rc_mt_insp}): ${err_mt_insp}")
endif()
assert_no_canary("${out_mt_insp}" "multi-prim textured inspect-package stdout")
set(verify_mt_inspect "${OMEGA_TEST_WORK_ROOT}/verify_mt_inspect.py")
file(WRITE "${verify_mt_inspect}" [=[
import json, sys
doc = json.loads(sys.argv[1])
assert doc["command"] == "inspect-package"
assert doc["chunk_count"] == 3
assert doc["dependency_graph_ok"] is True
cc = doc["chunk_counts"]
assert cc["spatial_mesh"] == 1 and cc["material_catalog"] == 1 and cc["texture_storage"] == 1
by_kind = {ch["kind"]: ch for ch in doc["chunks"]}
assert by_kind["spatial_mesh"]["name"] == "glb/mesh/multi_prim_textured" and by_kind["spatial_mesh"]["payload_bytes"] > 0
assert by_kind["material_catalog"]["name"] == "glb/materials" and by_kind["material_catalog"]["payload_bytes"] > 0
assert by_kind["texture_storage"]["name"] == "glb/texture_0" and by_kind["texture_storage"]["payload_bytes"] >= 64
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_mt_inspect}" "${out_mt_insp}"
    RESULT_VARIABLE rc_mti_py
    OUTPUT_VARIABLE out_mti_py
    ERROR_VARIABLE err_mti_py
)
if(NOT rc_mti_py STREQUAL "0")
    message(FATAL_ERROR "multi-prim textured inspect-package check failed: ${out_mti_py}\n${err_mti_py}\nRAW:\n${out_mt_insp}")
endif()

# cook-tree discovers and cooks textured .glb (SpatialMesh + MaterialCatalog + TextureStorage) alongside .vag under --strict.
set(glb_tree "${OMEGA_TEST_WORK_ROOT}/canary_glb_tree")
file(MAKE_DIRECTORY "${glb_tree}")
file(COPY_FILE "${sample_glb_out}" "${glb_tree}/canary_dcc_mesh.glb")
file(COPY_FILE "${strict_tree}/canary_audio_secret.vag" "${glb_tree}/canary_sound.vag")
set(glb_tree_pkg "${OMEGA_TEST_WORK_ROOT}/canary_glb_tree_pkg.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${glb_tree}" --output "${glb_tree_pkg}" --strict
    RESULT_VARIABLE rc_gt
    OUTPUT_VARIABLE out_gt
    ERROR_VARIABLE err_gt
    TIMEOUT 15
)
normalize_text(out_gt "${out_gt}")
normalize_text(err_gt "${err_gt}")
if(NOT rc_gt STREQUAL "0" OR NOT err_gt STREQUAL "")
    message(FATAL_ERROR "cook-tree with .glb --strict failed (rc=${rc_gt}): stdout=[${out_gt}] stderr=[${err_gt}]")
endif()
assert_no_canary("${out_gt}" "cook-tree .glb stdout")
string(JSON gt_chunks GET "${out_gt}" chunk_count)
string(JSON gt_spatial GET "${out_gt}" chunk_counts spatial_mesh)
string(JSON gt_matcat GET "${out_gt}" chunk_counts material_catalog)
string(JSON gt_texstor GET "${out_gt}" chunk_counts texture_storage)
string(JSON gt_pcm GET "${out_gt}" chunk_counts mono_pcm16)
string(JSON gt_fail GET "${out_gt}" failed_files)
string(JSON gt_unsup GET "${out_gt}" unsupported_files)
if(NOT gt_chunks STREQUAL "4" OR
   NOT gt_spatial STREQUAL "1" OR
   NOT gt_matcat STREQUAL "1" OR
   NOT gt_texstor STREQUAL "1" OR
   NOT gt_pcm STREQUAL "1" OR
   NOT gt_fail STREQUAL "0" OR
   NOT gt_unsup STREQUAL "0")
    message(FATAL_ERROR "cook-tree with .glb manifest mismatch: ${out_gt}")
endif()

# Corrupt .glb inside cook-tree --strict fails closed (rc=2, no output).
set(bad_glb_tree "${OMEGA_TEST_WORK_ROOT}/canary_bad_glb_tree")
file(MAKE_DIRECTORY "${bad_glb_tree}")
file(WRITE "${bad_glb_tree}/canary_corrupt.glb" "NOT_A_GLB_FILE")
set(bad_glb_tree_pkg "${OMEGA_TEST_WORK_ROOT}/canary_bad_glb_tree.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-tree "${bad_glb_tree}" --output "${bad_glb_tree_pkg}" --strict
    RESULT_VARIABLE rc_bgt
    OUTPUT_VARIABLE out_bgt
    ERROR_VARIABLE err_bgt
    TIMEOUT 10
)
if(NOT rc_bgt STREQUAL "2" OR NOT out_bgt STREQUAL "" OR EXISTS "${bad_glb_tree_pkg}")
    message(FATAL_ERROR "cook-tree --strict on corrupt .glb expected rc=2 and no output (got rc=${rc_bgt})")
endif()
assert_no_canary("${err_bgt}" "cook-tree corrupt .glb stderr")

# cook-glb negative checks: malformed GLB (rc=2), '..' traversal (rc=1), junction (rc=1), colliding path (rc=64).
set(corrupt_glb "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_input.glb")
set(corrupt_glb_out "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_glb_out.oocook")
file(WRITE "${corrupt_glb}" "CORRUPT_GLB_PAYLOAD")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${corrupt_glb}" --output "${corrupt_glb_out}"
    RESULT_VARIABLE rc_cg_bad
    OUTPUT_VARIABLE out_cg_bad
    ERROR_VARIABLE err_cg_bad
    TIMEOUT 10
)
if(NOT rc_cg_bad STREQUAL "2" OR NOT out_cg_bad STREQUAL "" OR EXISTS "${corrupt_glb_out}")
    message(FATAL_ERROR "cook-glb on malformed GLB expected rc=2 and no output (got rc=${rc_cg_bad})")
endif()
assert_no_canary("${err_cg_bad}" "malformed cook-glb stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${traversal_sub}/../dcc_prop_mesh.glb" --output "${corrupt_glb_out}"
    RESULT_VARIABLE rc_cg_trav_in
    OUTPUT_VARIABLE out_cg_trav_in
    ERROR_VARIABLE err_cg_trav_in
    TIMEOUT 10
)
if(NOT rc_cg_trav_in STREQUAL "1" OR NOT out_cg_trav_in STREQUAL "" OR EXISTS "${corrupt_glb_out}")
    message(FATAL_ERROR "cook-glb input '..' traversal expected rc=1 (got rc=${rc_cg_trav_in})")
endif()
assert_no_canary("${err_cg_trav_in}" "cook-glb traversal input stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${dcc_glb_in}" --output "${traversal_sub}/../canary_trav_glb.oocook"
    RESULT_VARIABLE rc_cg_trav_out
    OUTPUT_VARIABLE out_cg_trav_out
    ERROR_VARIABLE err_cg_trav_out
    TIMEOUT 10
)
if(NOT rc_cg_trav_out STREQUAL "1" OR NOT out_cg_trav_out STREQUAL "")
    message(FATAL_ERROR "cook-glb output '..' traversal expected rc=1 (got rc=${rc_cg_trav_out})")
endif()
assert_no_canary("${err_cg_trav_out}" "cook-glb traversal output stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${dcc_glb_in}" --output "${link_out_dir}/canary_nested_existing_child/canary_junc_glb.oocook"
    RESULT_VARIABLE rc_cg_junc
    OUTPUT_VARIABLE out_cg_junc
    ERROR_VARIABLE err_cg_junc
    TIMEOUT 10
)
if(NOT rc_cg_junc STREQUAL "1" OR NOT out_cg_junc STREQUAL "")
    message(FATAL_ERROR "cook-glb junction output expected rc=1 (got rc=${rc_cg_junc})")
endif()
assert_no_canary("${err_cg_junc}" "cook-glb junction output stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${dcc_glb_in}" --output "${dcc_glb_in}"
    RESULT_VARIABLE rc_cg_same
    OUTPUT_VARIABLE out_cg_same
    ERROR_VARIABLE err_cg_same
    TIMEOUT 10
)
if(NOT rc_cg_same STREQUAL "64" OR NOT out_cg_same STREQUAL "")
    message(FATAL_ERROR "cook-glb colliding input/output expected rc=64 (got rc=${rc_cg_same})")
endif()
assert_no_canary("${err_cg_same}" "cook-glb colliding stderr")

if(WIN32)
    set(dcc_glb_in_upper "${OMEGA_TEST_WORK_ROOT}/DCC_PROP_MESH.GLB")
    execute_process(
        COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-glb "${dcc_glb_in}" --output "${dcc_glb_in_upper}"
        RESULT_VARIABLE rc_cg_case
        OUTPUT_VARIABLE out_cg_case
        ERROR_VARIABLE err_cg_case
        TIMEOUT 10
    )
    if(NOT rc_cg_case STREQUAL "64" OR NOT out_cg_case STREQUAL "")
        message(FATAL_ERROR "cook-glb Windows case-colliding input/output expected rc=64 (got rc=${rc_cg_case})")
    endif()
    assert_no_canary("${err_cg_case}" "cook-glb case-colliding stderr")
endif()

# ---------------------------------------------------------------------------
# 11. cook-level from synthetic ISO9660 disc -> verify-package ->
#     inspect-package -> export-package -> negative validation & usage tests
# ---------------------------------------------------------------------------
set(level_disc_iso "${OMEGA_TEST_WORK_ROOT}/canary_level_disc_secret.iso")
set(level_pkg "${OMEGA_TEST_WORK_ROOT}/canary_level_minsk.oocook")
set(level_export_dir "${OMEGA_TEST_WORK_ROOT}/canary_level_export")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --level MINSK --output "${level_pkg}"
    RESULT_VARIABLE rc_cl
    OUTPUT_VARIABLE out_cl
    ERROR_VARIABLE err_cl
    TIMEOUT 15
)
normalize_text(out_cl "${out_cl}")
normalize_text(err_cl "${err_cl}")
if(NOT rc_cl STREQUAL "0" OR NOT err_cl STREQUAL "")
    message(FATAL_ERROR "cook-level failed (rc=${rc_cl}): stdout=[${out_cl}] stderr=[${err_cl}]")
endif()
assert_no_canary("${out_cl}" "cook-level stdout")
assert_no_canary("${err_cl}" "cook-level stderr")

string(JSON cl_ver GET "${out_cl}" schema_version)
string(JSON cl_cmd GET "${out_cl}" command)
string(JSON cl_chunks GET "${out_cl}" chunk_count)
string(JSON cl_spatial GET "${out_cl}" chunk_counts spatial_mesh)
string(JSON cl_matcat GET "${out_cl}" chunk_counts material_catalog)
string(JSON cl_texstor GET "${out_cl}" chunk_counts texture_storage)
string(JSON cl_pcm GET "${out_cl}" chunk_counts mono_pcm16)
string(JSON cl_model GET "${out_cl}" chunk_counts model)
string(JSON cl_anim GET "${out_cl}" chunk_counts animation_clip)
string(JSON cl_manifest GET "${out_cl}" chunk_counts scene_manifest)
string(JSON cl_other GET "${out_cl}" chunk_counts other)
string(JSON cl_tex_avail GET "${out_cl}" textures_available)
string(JSON cl_tex_cooked GET "${out_cl}" textures_cooked)
string(JSON cl_audio_cooked GET "${out_cl}" audio_clips_cooked)
string(JSON cl_audio_trunc GET "${out_cl}" audio_truncated)
string(JSON cl_bytes GET "${out_cl}" package_bytes)
string(JSON cl_sha GET "${out_cl}" sha256)
if(NOT cl_ver STREQUAL "1" OR
   NOT cl_cmd STREQUAL "cook-level" OR
   NOT cl_chunks STREQUAL "4" OR
   NOT cl_spatial STREQUAL "1" OR
   NOT cl_matcat STREQUAL "1" OR
   NOT cl_texstor STREQUAL "1" OR
   NOT cl_pcm STREQUAL "1" OR
   NOT cl_model STREQUAL "0" OR
   NOT cl_anim STREQUAL "0" OR
   NOT cl_manifest STREQUAL "0" OR
   NOT cl_other STREQUAL "0" OR
   NOT cl_tex_avail STREQUAL "1" OR
   NOT cl_tex_cooked STREQUAL "1" OR
   NOT cl_audio_cooked STREQUAL "1" OR
   (NOT cl_audio_trunc STREQUAL "OFF" AND NOT cl_audio_trunc STREQUAL "false"))
    message(FATAL_ERROR "cook-level manifest mismatch: ${out_cl}")
endif()
string(LENGTH "${cl_sha}" cl_sha_len)
if(NOT cl_sha_len EQUAL 64)
    message(FATAL_ERROR "cook-level expected 64-char sha256, got: ${cl_sha}")
endif()
foreach(retail_tok IN ITEMS "MINSK" "CELLA" "ALPHA" "BASE" "SOUND")
    string(FIND "${out_cl}" "${retail_tok}" cl_tok_pos)
    if(NOT cl_tok_pos EQUAL -1)
        message(FATAL_ERROR "cook-level stdout leaked retail/member token '${retail_tok}': ${out_cl}")
    endif()
endforeach()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" verify-package "${level_pkg}"
    RESULT_VARIABLE rc_cl_ver
    OUTPUT_VARIABLE out_cl_ver
    ERROR_VARIABLE err_cl_ver
    TIMEOUT 15
)
normalize_text(out_cl_ver "${out_cl_ver}")
normalize_text(err_cl_ver "${err_cl_ver}")
if(NOT rc_cl_ver STREQUAL "0" OR NOT err_cl_ver STREQUAL "")
    message(FATAL_ERROR "verify-package on cook-level output failed (rc=${rc_cl_ver}): ${err_cl_ver}")
endif()
assert_no_canary("${out_cl_ver}" "cook-level verify-package stdout")
string(JSON clv_valid GET "${out_cl_ver}" valid)
string(JSON clv_chunks GET "${out_cl_ver}" chunk_count)
string(JSON clv_bytes GET "${out_cl_ver}" package_bytes)
string(JSON clv_sha GET "${out_cl_ver}" sha256)
if((NOT clv_valid STREQUAL "ON" AND NOT clv_valid STREQUAL "true") OR
   NOT clv_chunks STREQUAL "4" OR
   NOT clv_bytes STREQUAL "${cl_bytes}" OR
   NOT clv_sha STREQUAL "${cl_sha}")
    message(FATAL_ERROR "verify-package on cook-level output mismatch: ${out_cl_ver}")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" inspect-package "${level_pkg}"
    RESULT_VARIABLE rc_cl_insp
    OUTPUT_VARIABLE out_cl_insp
    ERROR_VARIABLE err_cl_insp
    TIMEOUT 15
)
normalize_text(out_cl_insp "${out_cl_insp}")
normalize_text(err_cl_insp "${err_cl_insp}")
if(NOT rc_cl_insp STREQUAL "0" OR NOT err_cl_insp STREQUAL "")
    message(FATAL_ERROR "inspect-package on cook-level output failed (rc=${rc_cl_insp}): ${err_cl_insp}")
endif()
assert_no_canary("${out_cl_insp}" "cook-level inspect-package stdout")
set(verify_level_inspect "${OMEGA_TEST_WORK_ROOT}/verify_level_inspect.py")
file(WRITE "${verify_level_inspect}" [=[
import json, sys

raw = sys.argv[1]
expected_sha = sys.argv[2]
expected_bytes = int(sys.argv[3])

upper_raw = raw.upper()
for forbidden in ("MINSK", "CELLA", "ALPHA", "BASE", "SOUND"):
    assert forbidden not in upper_raw, f"cook-level inspect-package leaked token {forbidden!r}: {raw}"

doc = json.loads(raw)
assert doc["schema_version"] == 1
assert doc["command"] == "inspect-package"
assert doc["package_bytes"] == expected_bytes
assert doc["sha256"] == expected_sha
assert doc["chunk_count"] == 4
assert doc["dependency_graph_ok"] is True

cc = doc["chunk_counts"]
assert cc["spatial_mesh"] == 1
assert cc["material_catalog"] == 1
assert cc["texture_storage"] == 1
assert cc["mono_pcm16"] == 1
assert cc["model"] == 0 and cc["animation_clip"] == 0 and cc["scene_manifest"] == 0 and cc["other"] == 0

chunks = doc["chunks"]
assert isinstance(chunks, list) and len(chunks) == 4
actual_pairs = {(ch["kind"], ch["name"]) for ch in chunks}
expected_pairs = {
    ("spatial_mesh", "level/cell_0000/spatial"),
    ("material_catalog", "level/cell_0000/materials"),
    ("texture_storage", "level/texture_0000"),
    ("mono_pcm16", "level/audio_0000"),
}
assert actual_pairs == expected_pairs, f"unexpected chunk names: {actual_pairs} != {expected_pairs}"
for ch in chunks:
    assert isinstance(ch["payload_bytes"], int) and ch["payload_bytes"] > 0, f"bad payload_bytes: {ch}"
]=])
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_level_inspect}" "${out_cl_insp}" "${cl_sha}" "${cl_bytes}"
    RESULT_VARIABLE rc_cli_py
    OUTPUT_VARIABLE out_cli_py
    ERROR_VARIABLE err_cli_py
)
if(NOT rc_cli_py STREQUAL "0")
    message(FATAL_ERROR "cook-level inspect-package verification failed: ${out_cli_py}\n${err_cli_py}\nRAW:\n${out_cl_insp}")
endif()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" export-package "${level_pkg}" --out-dir "${level_export_dir}"
    RESULT_VARIABLE rc_cl_exp
    OUTPUT_VARIABLE out_cl_exp
    ERROR_VARIABLE err_cl_exp
    TIMEOUT 15
)
normalize_text(out_cl_exp "${out_cl_exp}")
normalize_text(err_cl_exp "${err_cl_exp}")
if(NOT rc_cl_exp STREQUAL "0" OR NOT err_cl_exp STREQUAL "")
    message(FATAL_ERROR "export-package on cook-level output failed (rc=${rc_cl_exp}): ${err_cl_exp}")
endif()
assert_no_canary("${out_cl_exp}" "cook-level export-package stdout")
string(JSON cle_glb GET "${out_cl_exp}" exported_glb)
string(JSON cle_wav GET "${out_cl_exp}" exported_wav)
if(NOT cle_glb STREQUAL "1" OR NOT cle_wav STREQUAL "1")
    message(FATAL_ERROR "export-package on cook-level output mismatch: ${out_cl_exp}")
endif()

# Negative tests:
# 1. Missing level (rc=2), malformed .TDX inside TEX.HOG (rc=2, no .oocook written),
#    --max-textures 999 (rc=64), --max-audio 999 (rc=64), missing --level (rc=64).
set(level_fail_pkg "${OMEGA_TEST_WORK_ROOT}/canary_level_fail.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --level MISSING --output "${level_fail_pkg}"
    RESULT_VARIABLE rc_cl_miss
    OUTPUT_VARIABLE out_cl_miss
    ERROR_VARIABLE err_cl_miss
    TIMEOUT 10
)
if(NOT rc_cl_miss STREQUAL "2" OR NOT out_cl_miss STREQUAL "" OR EXISTS "${level_fail_pkg}")
    message(FATAL_ERROR "cook-level --level MISSING expected rc=2 and empty stdout (got rc=${rc_cl_miss})")
endif()
assert_no_canary("${err_cl_miss}" "cook-level MISSING stderr")

set(bad_tdx_iso "${OMEGA_TEST_WORK_ROOT}/canary_bad_tdx_secret.iso")
set(bad_tdx_pkg "${OMEGA_TEST_WORK_ROOT}/canary_bad_tdx_out.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${bad_tdx_iso}" --level MINSK --output "${bad_tdx_pkg}"
    RESULT_VARIABLE rc_cl_badtdx
    OUTPUT_VARIABLE out_cl_badtdx
    ERROR_VARIABLE err_cl_badtdx
    TIMEOUT 15
)
if(NOT rc_cl_badtdx STREQUAL "2" OR NOT out_cl_badtdx STREQUAL "" OR EXISTS "${bad_tdx_pkg}")
    message(FATAL_ERROR "cook-level malformed .TDX expected rc=2, empty stdout, and no output file (got rc=${rc_cl_badtdx}, stderr=[${err_cl_badtdx}])")
endif()
assert_no_canary("${err_cl_badtdx}" "cook-level malformed TDX stderr")
foreach(bad_tok IN ITEMS "BADTEX" "CORRUPT_TDX" "MINSK")
    string(FIND "${err_cl_badtdx}" "${bad_tok}" bad_tok_pos)
    if(NOT bad_tok_pos EQUAL -1)
        message(FATAL_ERROR "cook-level malformed TDX stderr leaked '${bad_tok}': ${err_cl_badtdx}")
    endif()
endforeach()

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --level MINSK --output "${level_fail_pkg}" --max-textures 999
    RESULT_VARIABLE rc_cl_range
    OUTPUT_VARIABLE out_cl_range
    ERROR_VARIABLE err_cl_range
    TIMEOUT 10
)
if(NOT rc_cl_range STREQUAL "64" OR NOT out_cl_range STREQUAL "" OR EXISTS "${level_fail_pkg}")
    message(FATAL_ERROR "cook-level --max-textures 999 expected rc=64 and empty stdout (got rc=${rc_cl_range})")
endif()
assert_no_canary("${err_cl_range}" "cook-level max-textures range stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --level MINSK --output "${level_fail_pkg}" --max-audio 999
    RESULT_VARIABLE rc_cl_audrange
    OUTPUT_VARIABLE out_cl_audrange
    ERROR_VARIABLE err_cl_audrange
    TIMEOUT 10
)
if(NOT rc_cl_audrange STREQUAL "64" OR NOT out_cl_audrange STREQUAL "" OR EXISTS "${level_fail_pkg}")
    message(FATAL_ERROR "cook-level --max-audio 999 expected rc=64 and empty stdout (got rc=${rc_cl_audrange})")
endif()
assert_no_canary("${err_cl_audrange}" "cook-level max-audio range stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --output "${level_fail_pkg}"
    RESULT_VARIABLE rc_cl_nolevel
    OUTPUT_VARIABLE out_cl_nolevel
    ERROR_VARIABLE err_cl_nolevel
    TIMEOUT 10
)
if(NOT rc_cl_nolevel STREQUAL "64" OR NOT out_cl_nolevel STREQUAL "" OR EXISTS "${level_fail_pkg}")
    message(FATAL_ERROR "cook-level missing --level expected rc=64 and empty stdout (got rc=${rc_cl_nolevel})")
endif()
assert_no_canary("${err_cl_nolevel}" "cook-level missing --level stderr")

# 2. Same-file overwrite protection (--output pointing at input ISO -> rc=64, ISO bytes untouched).
file(SHA256 "${level_disc_iso}" level_iso_sha_before)
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --level MINSK --output "${level_disc_iso}"
    RESULT_VARIABLE rc_cl_same
    OUTPUT_VARIABLE out_cl_same
    ERROR_VARIABLE err_cl_same
    TIMEOUT 10
)
if(NOT rc_cl_same STREQUAL "64" OR NOT out_cl_same STREQUAL "")
    message(FATAL_ERROR "cook-level same-file overwrite expected rc=64 and empty stdout (got rc=${rc_cl_same})")
endif()
assert_no_canary("${err_cl_same}" "cook-level same-file overwrite stderr")
file(SHA256 "${level_disc_iso}" level_iso_sha_after)
if(NOT level_iso_sha_after STREQUAL "${level_iso_sha_before}")
    message(FATAL_ERROR "cook-level same-file collision modified input ISO bytes!")
endif()

if(WIN32)
    set(level_disc_iso_upper "${OMEGA_TEST_WORK_ROOT}/CANARY_LEVEL_DISC_SECRET.ISO")
    execute_process(
        COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --level MINSK --output "${level_disc_iso_upper}"
        RESULT_VARIABLE rc_cl_same_case
        OUTPUT_VARIABLE out_cl_same_case
        ERROR_VARIABLE err_cl_same_case
        TIMEOUT 10
    )
    if(NOT rc_cl_same_case STREQUAL "64" OR NOT out_cl_same_case STREQUAL "")
        message(FATAL_ERROR "cook-level Windows case-folded same-file overwrite expected rc=64 (got rc=${rc_cl_same_case})")
    endif()
    assert_no_canary("${err_cl_same_case}" "cook-level case-folded same-file overwrite stderr")
    file(SHA256 "${level_disc_iso}" level_iso_sha_after_case)
    if(NOT level_iso_sha_after_case STREQUAL "${level_iso_sha_before}")
        message(FATAL_ERROR "cook-level case-folded collision modified input ISO bytes!")
    endif()
endif()

# 3. Directory <data-root>: reject --output inside or identical to <data-root> (rc=64),
#    while still allowing sibling output sharing a string prefix (<dir>_out.oocook).
set(level_dir_root "${OMEGA_TEST_WORK_ROOT}/canary_level_dir_secret")
set(level_dir_nested_out "${level_dir_root}/nested.oocook")
set(level_dir_deep_out "${level_dir_root}/GAMEDATA/MINSK/nested.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_dir_root}" --level MINSK --output "${level_dir_nested_out}"
    RESULT_VARIABLE rc_cl_dir_nested
    OUTPUT_VARIABLE out_cl_dir_nested
    ERROR_VARIABLE err_cl_dir_nested
    TIMEOUT 10
)
if(NOT rc_cl_dir_nested STREQUAL "64" OR NOT out_cl_dir_nested STREQUAL "" OR EXISTS "${level_dir_nested_out}")
    message(FATAL_ERROR "cook-level --output inside <data-root> expected rc=64, empty stdout, and no file written (got rc=${rc_cl_dir_nested})")
endif()
assert_no_canary("${err_cl_dir_nested}" "cook-level nested dir output stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_dir_root}" --level MINSK --output "${level_dir_deep_out}"
    RESULT_VARIABLE rc_cl_dir_deep
    OUTPUT_VARIABLE out_cl_dir_deep
    ERROR_VARIABLE err_cl_dir_deep
    TIMEOUT 10
)
if(NOT rc_cl_dir_deep STREQUAL "64" OR NOT out_cl_dir_deep STREQUAL "" OR EXISTS "${level_dir_deep_out}")
    message(FATAL_ERROR "cook-level --output deep inside <data-root> expected rc=64 and no file written (got rc=${rc_cl_dir_deep})")
endif()
assert_no_canary("${err_cl_dir_deep}" "cook-level deep nested dir output stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_dir_root}" --level MINSK --output "${level_dir_root}"
    RESULT_VARIABLE rc_cl_dir_same
    OUTPUT_VARIABLE out_cl_dir_same
    ERROR_VARIABLE err_cl_dir_same
    TIMEOUT 10
)
if(NOT rc_cl_dir_same STREQUAL "64" OR NOT out_cl_dir_same STREQUAL "")
    message(FATAL_ERROR "cook-level --output identical to <data-root> dir expected rc=64 (got rc=${rc_cl_dir_same})")
endif()
assert_no_canary("${err_cl_dir_same}" "cook-level identical dir output stderr")

if(WIN32)
    set(level_dir_case_out "${OMEGA_TEST_WORK_ROOT}/CANARY_LEVEL_DIR_SECRET/case_nested.oocook")
    execute_process(
        COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_dir_root}" --level MINSK --output "${level_dir_case_out}"
        RESULT_VARIABLE rc_cl_dir_case
        OUTPUT_VARIABLE out_cl_dir_case
        ERROR_VARIABLE err_cl_dir_case
        TIMEOUT 10
    )
    if(NOT rc_cl_dir_case STREQUAL "64" OR NOT out_cl_dir_case STREQUAL "" OR EXISTS "${level_dir_root}/case_nested.oocook")
        message(FATAL_ERROR "cook-level Windows case-folded --output inside <data-root> expected rc=64 (got rc=${rc_cl_dir_case})")
    endif()
    assert_no_canary("${err_cl_dir_case}" "cook-level case-folded dir output stderr")
endif()

set(level_dir_sibling_out "${OMEGA_TEST_WORK_ROOT}/canary_level_dir_secret_out.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_dir_root}" --level MINSK --output "${level_dir_sibling_out}"
    RESULT_VARIABLE rc_cl_dir_sib
    OUTPUT_VARIABLE out_cl_dir_sib
    ERROR_VARIABLE err_cl_dir_sib
    TIMEOUT 15
)
normalize_text(out_cl_dir_sib "${out_cl_dir_sib}")
normalize_text(err_cl_dir_sib "${err_cl_dir_sib}")
if(NOT rc_cl_dir_sib STREQUAL "0" OR NOT err_cl_dir_sib STREQUAL "" OR NOT EXISTS "${level_dir_sibling_out}")
    message(FATAL_ERROR "cook-level directory <data-root> to sibling <dir>_out.oocook failed (rc=${rc_cl_dir_sib}): stderr=[${err_cl_dir_sib}]")
endif()
assert_no_canary("${out_cl_dir_sib}" "cook-level directory sibling stdout")

# 4. '..' traversal and junction/symlink rejection on cook-level input and --output (rc=1).
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${traversal_sub}/../canary_level_disc_secret.iso" --level MINSK --output "${level_fail_pkg}"
    RESULT_VARIABLE rc_cl_trav_in
    OUTPUT_VARIABLE out_cl_trav_in
    ERROR_VARIABLE err_cl_trav_in
    TIMEOUT 10
)
if(NOT rc_cl_trav_in STREQUAL "1" OR NOT out_cl_trav_in STREQUAL "" OR EXISTS "${level_fail_pkg}")
    message(FATAL_ERROR "cook-level input '..' traversal expected rc=1 and no output (got rc=${rc_cl_trav_in})")
endif()
assert_no_canary("${err_cl_trav_in}" "cook-level traversal input stderr")

set(level_trav_out_target "${OMEGA_TEST_WORK_ROOT}/canary_level_trav_out.oocook")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --level MINSK --output "${traversal_sub}/../canary_level_trav_out.oocook"
    RESULT_VARIABLE rc_cl_trav_out
    OUTPUT_VARIABLE out_cl_trav_out
    ERROR_VARIABLE err_cl_trav_out
    TIMEOUT 10
)
if(NOT rc_cl_trav_out STREQUAL "1" OR NOT out_cl_trav_out STREQUAL "" OR EXISTS "${level_trav_out_target}")
    message(FATAL_ERROR "cook-level output '..' traversal expected rc=1 and no output (got rc=${rc_cl_trav_out})")
endif()
assert_no_canary("${err_cl_trav_out}" "cook-level traversal output stderr")

file(COPY_FILE "${level_disc_iso}" "${nested_child_target}/canary_junc_level.iso")
execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${link_out_dir}/canary_nested_existing_child/canary_junc_level.iso" --level MINSK --output "${level_fail_pkg}"
    RESULT_VARIABLE rc_cl_junc_in
    OUTPUT_VARIABLE out_cl_junc_in
    ERROR_VARIABLE err_cl_junc_in
    TIMEOUT 10
)
if(NOT rc_cl_junc_in STREQUAL "1" OR NOT out_cl_junc_in STREQUAL "" OR EXISTS "${level_fail_pkg}")
    message(FATAL_ERROR "cook-level junction input expected rc=1 and no output (got rc=${rc_cl_junc_in})")
endif()
assert_no_canary("${err_cl_junc_in}" "cook-level junction input stderr")

execute_process(
    COMMAND "${OMEGA_ASSETC_EXECUTABLE}" cook-level "${level_disc_iso}" --level MINSK --output "${link_out_dir}/canary_nested_existing_child/canary_junc_level_out.oocook"
    RESULT_VARIABLE rc_cl_junc_out
    OUTPUT_VARIABLE out_cl_junc_out
    ERROR_VARIABLE err_cl_junc_out
    TIMEOUT 10
)
if(NOT rc_cl_junc_out STREQUAL "1" OR NOT out_cl_junc_out STREQUAL "" OR EXISTS "${nested_child_target}/canary_junc_level_out.oocook")
    message(FATAL_ERROR "cook-level junction output expected rc=1 and no output (got rc=${rc_cl_junc_out})")
endif()
assert_no_canary("${err_cl_junc_out}" "cook-level junction output stderr")

file(REMOVE_RECURSE "${OMEGA_TEST_WORK_ROOT}")
