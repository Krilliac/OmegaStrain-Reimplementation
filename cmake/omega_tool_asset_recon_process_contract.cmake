cmake_minimum_required(VERSION 3.28)

if(NOT DEFINED OMEGA_TOOL_EXECUTABLE OR OMEGA_TOOL_EXECUTABLE STREQUAL "")
    message(FATAL_ERROR "OMEGA_TOOL_EXECUTABLE is required")
endif()
if(NOT IS_ABSOLUTE "${OMEGA_TOOL_EXECUTABLE}" OR
   NOT EXISTS "${OMEGA_TOOL_EXECUTABLE}" OR
   IS_DIRECTORY "${OMEGA_TOOL_EXECUTABLE}")
    message(FATAL_ERROR "OMEGA_TOOL_EXECUTABLE must name an existing absolute file")
endif()
if(NOT DEFINED OMEGA_TEST_WORK_ROOT OR OMEGA_TEST_WORK_ROOT STREQUAL "")
    message(FATAL_ERROR "OMEGA_TEST_WORK_ROOT is required")
endif()

find_program(OMEGA_PYTHON_EXECUTABLE NAMES python3 python REQUIRED)

file(REMOVE_RECURSE "${OMEGA_TEST_WORK_ROOT}")
file(MAKE_DIRECTORY "${OMEGA_TEST_WORK_ROOT}")

set(fixture_gen_script "${OMEGA_TEST_WORK_ROOT}/make_fixtures.py")
file(WRITE "${fixture_gen_script}" [=[
import pathlib, struct, sys

root = pathlib.Path(sys.argv[1])
recon_dir = root / "canary_recon_root_98765"
recon_dir.mkdir(parents=True, exist_ok=True)

# 1. Valid synthetic VAG (64 bytes)
vag = bytearray(48 + 16)
vag[0:4] = b"VAGp"
struct.pack_into(">IIII", vag, 4, 0x20, 0, 16, 22050)
(recon_dir / "canary_audio_secret.vag").write_bytes(bytes(vag))

# 2. Valid synthetic TBL (144 bytes)
tbl = bytearray([0xA5] * 144)
tbl[128:144] = bytes(16)
(recon_dir / "canary_table_secret.tbl").write_bytes(bytes(tbl))

# 3. Unknown format (.dat)
(recon_dir / "canary_unknown_secret.dat").write_bytes(b"SECRET_PAYLOAD_TEXT")

# 4. Valid synthetic VUM with 1 VIF visual geometry batch (4 vertices -> 2 triangles)
vif = bytearray()
def vif_code(cmd, num, imm=0):
    vif.extend(struct.pack("<HBB", imm, num, cmd))

vif_code(0x6C, 2)  # V4-32 anchors
vif.extend(struct.pack("<4f4f", -10.0, -20.0, -2.0, 1.0, -6.0, -16.0, 2.0, 1.0))
vif_code(0x69, 4)  # V3-16 positions
for s in (0, 32767, -32768, 16384):
    vif.extend(struct.pack("<3h", s, s, s))
while len(vif) % 4 != 0:
    vif.append(0)
vif_code(0x6A, 4)  # V3-8 colors
for _ in range(4):
    vif.extend(bytes([255, 128, 0]))
while len(vif) % 4 != 0:
    vif.append(0)
vif_code(0x65, 4)  # V2-16 UVs
for idx in range(4):
    vif.extend(struct.pack("<2h", 4096 if idx == 0 else 2048, 1024))
while len(vif) % 16 != 0:
    vif.append(0)

names_end = 116
materials_end = 208
target_count = 1
pair_count = 1
qp_begin = materials_end + target_count * 16
metadata_end = qp_begin + pair_count * 32
middle_begin = (metadata_end + 15) & ~15
final_begin = middle_begin + 16
batch_start_rel = 16
batch_end_rel = batch_start_rel + len(vif)
aligned_after_batch = (batch_end_rel + 15) & ~15
ref_q_rel = aligned_after_batch + 4
ref_p0_rel = ref_q_rel + 4
ref_p2_rel = ref_p0_rel + 4
ref_p3_rel = ref_p2_rel + 4
primary_end = final_begin + ref_p3_rel + 16
vum = bytearray(primary_end + 16)
vum[0:4] = b"VUMS"
struct.pack_into("<I", vum, 12, pair_count * 2 + 1)
struct.pack_into("<I", vum, 16, target_count)
struct.pack_into("<I", vum, 20, 1)
struct.pack_into("<I", vum, 24, 1)
struct.pack_into("<5I", vum, 80, names_end, materials_end, primary_end, middle_begin, final_begin)
vum[112:114] = b"A\x00"
vum[names_end:names_end + 4] = b"MTRL"
struct.pack_into("<9I", vum, names_end + 56, 0, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 2, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 1)
struct.pack_into("<I", vum, materials_end + 8, qp_begin)
struct.pack_into("<I", vum, qp_begin + 4, middle_begin)
struct.pack_into("<I", vum, qp_begin + 12, final_begin + ref_q_rel)
p_off = qp_begin + 16
struct.pack_into("<I", vum, p_off + 0, final_begin + ref_p0_rel)
struct.pack_into("<I", vum, p_off + 8, final_begin + ref_p2_rel)
struct.pack_into("<I", vum, p_off + 12, final_begin + ref_p3_rel)
struct.pack_into("<I", vum, middle_begin + 4, final_begin + batch_start_rel)
vum[final_begin + batch_start_rel:final_begin + batch_end_rel] = vif
vum[primary_end:] = bytes([0xC3] * 16)
(root / "canary_visual_secret.vum").write_bytes(bytes(vum))
(root / "canary_bad_secret.vum").write_bytes(b"NOT_A_VUM_FILE")

# 5. Valid synthetic POP with 1 NPC, 2 NOD (2 links), 5 BOX
npc_body = bytearray()
rec_start = len(npc_body)
npc_body.extend(struct.pack("<II", 12, 101))
npc_body.extend(b"CANARY_MODEL_SECRET\x00")
while (len(npc_body) - rec_start) % 4 != 0:
    npc_body.append(0)
npc_body.extend(struct.pack("<III3f4f", 0xFFFFFF00, 200, 100, 1.5, -2.5, 3.0, 0.0, 0.0, 0.0, 1.0))

nod_body = bytearray()
for nid, pos, links in (
    (1, (0.0, 0.0, 0.0), [(1, 10)]),
    (2, (4.0, 5.0, 6.0), [(0, 20)]),
):
    nod_body.extend(struct.pack("<IIII3f6fI", 12, nid, 0, 0, pos[0], pos[1], pos[2], 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, len(links)))
    for nbr, wt in links:
        nod_body.extend(struct.pack("<II", nbr, wt))

pop = bytearray()
pop.extend(struct.pack("<I", 70))
pop.extend(b"TER:")
pop.extend(struct.pack("<I", 0))
pop.extend(b"NPC:")
pop.extend(struct.pack("<I", 1))
pop.extend(npc_body)
pop.extend(b"WPN:")
pop.extend(struct.pack("<I", 0))
pop.extend(b"NOD:")
pop.extend(struct.pack("<I", 2))
pop.extend(nod_body)
pop.extend(b"BOX:")
pop.extend(struct.pack("<I", 5))
(root / "canary_objects_secret.pop").write_bytes(bytes(pop))
(root / "canary_bad_secret.pop").write_bytes(b"BAD_POP_DATA")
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
    foreach(needle IN ITEMS "canary_" "CANARY_MODEL_SECRET" "SECRET_PAYLOAD_TEXT" "${OMEGA_TEST_WORK_ROOT}")
        string(FIND "${text}" "${needle}" pos)
        if(NOT pos EQUAL -1)
            message(FATAL_ERROR "${context}: leaked private/canary token '${needle}' in output:\n${text}")
        endif()
    endforeach()
endfunction()

set(recon_root "${OMEGA_TEST_WORK_ROOT}/canary_recon_root_98765")
set(private_jsonl "${OMEGA_TEST_WORK_ROOT}/private_records.jsonl")

# ---------------------------------------------------------------------------
# 1. asset-recon-tree (public only)
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-tree "${recon_root}"
    RESULT_VARIABLE rc
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    TIMEOUT 15
)
normalize_text(out "${out}")
normalize_text(err "${err}")
if(NOT rc STREQUAL "0")
    message(FATAL_ERROR "asset-recon-tree failed (rc=${rc}): stdout=[${out}] stderr=[${err}]")
endif()
if(NOT err STREQUAL "")
    message(FATAL_ERROR "asset-recon-tree expected empty stderr, got: [${err}]")
endif()
assert_no_canary("${out}" "asset-recon-tree stdout")
assert_no_canary("${err}" "asset-recon-tree stderr")

string(JSON recon_reconciled GET "${out}" reconciled)
string(JSON recon_discovered GET "${out}" discovered_nodes)
string(JSON recon_canonical GET "${out}" outcome_counts canonical_decoded)
string(JSON recon_passive GET "${out}" outcome_counts passive_described)
string(JSON recon_unknown GET "${out}" outcome_counts unknown_format)
if(NOT recon_reconciled STREQUAL "ON" AND NOT recon_reconciled STREQUAL "true")
    message(FATAL_ERROR "asset-recon-tree reconciled != true: ${recon_reconciled}")
endif()
if(NOT recon_discovered STREQUAL "3" OR
   NOT recon_canonical STREQUAL "1" OR
   NOT recon_passive STREQUAL "1" OR
   NOT recon_unknown STREQUAL "1")
    message(FATAL_ERROR "asset-recon-tree count mismatch: ${out}")
endif()
if(EXISTS "${private_jsonl}")
    message(FATAL_ERROR "private JSONL must not be created unless explicitly requested")
endif()

# ---------------------------------------------------------------------------
# 2. asset-recon-tree --private-jsonl
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-tree "${recon_root}" --private-jsonl "${private_jsonl}"
    RESULT_VARIABLE rc2
    OUTPUT_VARIABLE out2
    ERROR_VARIABLE err2
    TIMEOUT 15
)
normalize_text(out2 "${out2}")
normalize_text(err2 "${err2}")
if(NOT rc2 STREQUAL "0" OR NOT out2 STREQUAL out OR NOT err2 STREQUAL "")
    message(FATAL_ERROR "asset-recon-tree --private-jsonl mismatch (rc=${rc2})")
endif()
assert_no_canary("${out2}" "asset-recon-tree --private-jsonl stdout")
if(NOT EXISTS "${private_jsonl}")
    message(FATAL_ERROR "private JSONL file was not created")
endif()
file(STRINGS "${private_jsonl}" private_lines)
list(LENGTH private_lines private_line_count)
if(NOT private_line_count EQUAL 3)
    message(FATAL_ERROR "expected 3 private JSONL lines, got ${private_line_count}")
endif()
foreach(line IN LISTS private_lines)
    string(JSON is_priv GET "${line}" owner_private_non_public)
    if(NOT is_priv STREQUAL "ON" AND NOT is_priv STREQUAL "true")
        message(FATAL_ERROR "private JSONL line missing owner_private_non_public=true: ${line}")
    endif()
endforeach()

# ---------------------------------------------------------------------------
# 3. asset-recon-tree error cases (missing root, file-as-root, invalid flag)
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-tree "${OMEGA_TEST_WORK_ROOT}/canary_missing_dir"
    RESULT_VARIABLE rc_missing
    OUTPUT_VARIABLE out_missing
    ERROR_VARIABLE err_missing
    TIMEOUT 10
)
if(NOT rc_missing STREQUAL "1" OR NOT out_missing STREQUAL "")
    message(FATAL_ERROR "asset-recon-tree missing root expected rc=1 and empty stdout (got rc=${rc_missing})")
endif()
assert_no_canary("${err_missing}" "asset-recon-tree missing root stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-tree "${OMEGA_TEST_WORK_ROOT}/canary_visual_secret.vum"
    RESULT_VARIABLE rc_file_root
    OUTPUT_VARIABLE out_file_root
    ERROR_VARIABLE err_file_root
    TIMEOUT 10
)
if(NOT rc_file_root STREQUAL "1" OR NOT out_file_root STREQUAL "")
    message(FATAL_ERROR "asset-recon-tree non-dir root expected rc=1 and empty stdout (got rc=${rc_file_root})")
endif()
assert_no_canary("${err_file_root}" "asset-recon-tree non-dir root stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-tree "${recon_root}" --bogus "${private_jsonl}"
    RESULT_VARIABLE rc_bad_flag
    OUTPUT_VARIABLE out_bad_flag
    ERROR_VARIABLE err_bad_flag
    TIMEOUT 10
)
if(NOT rc_bad_flag STREQUAL "64" OR NOT out_bad_flag STREQUAL "")
    message(FATAL_ERROR "asset-recon-tree bad flag expected rc=64 and empty stdout (got rc=${rc_bad_flag})")
endif()

# ---------------------------------------------------------------------------
# 4. vum-visual-inspect-file (valid + malformed + missing)
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" vum-visual-inspect-file "${OMEGA_TEST_WORK_ROOT}/canary_visual_secret.vum"
    RESULT_VARIABLE rc_vum
    OUTPUT_VARIABLE out_vum
    ERROR_VARIABLE err_vum
    TIMEOUT 10
)
normalize_text(out_vum "${out_vum}")
normalize_text(err_vum "${err_vum}")
if(NOT rc_vum STREQUAL "0" OR NOT err_vum STREQUAL "")
    message(FATAL_ERROR "vum-visual-inspect-file failed (rc=${rc_vum}): stdout=[${out_vum}] stderr=[${err_vum}]")
endif()
assert_no_canary("${out_vum}" "vum-visual-inspect-file stdout")
string(JSON vum_schema GET "${out_vum}" schema)
string(JSON vum_meshes GET "${out_vum}" mesh_count)
string(JSON vum_verts GET "${out_vum}" total_vertices)
string(JSON vum_tris GET "${out_vum}" total_triangles)
if(NOT vum_schema STREQUAL "omega_vum_visual_inspect_v1" OR
   NOT vum_meshes STREQUAL "1" OR
   NOT vum_verts STREQUAL "4" OR
   NOT vum_tris STREQUAL "2")
    message(FATAL_ERROR "vum-visual-inspect-file JSON mismatch: ${out_vum}")
endif()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" vum-visual-inspect-file "${OMEGA_TEST_WORK_ROOT}/canary_bad_secret.vum"
    RESULT_VARIABLE rc_vum_bad
    OUTPUT_VARIABLE out_vum_bad
    ERROR_VARIABLE err_vum_bad
    TIMEOUT 10
)
if(NOT rc_vum_bad STREQUAL "2" OR NOT out_vum_bad STREQUAL "")
    message(FATAL_ERROR "vum-visual-inspect-file malformed expected rc=2 and empty stdout (got rc=${rc_vum_bad})")
endif()
assert_no_canary("${err_vum_bad}" "vum-visual-inspect-file malformed stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" vum-visual-inspect-file "${OMEGA_TEST_WORK_ROOT}/canary_missing.vum"
    RESULT_VARIABLE rc_vum_miss
    OUTPUT_VARIABLE out_vum_miss
    ERROR_VARIABLE err_vum_miss
    TIMEOUT 10
)
if(NOT rc_vum_miss STREQUAL "1" OR NOT out_vum_miss STREQUAL "")
    message(FATAL_ERROR "vum-visual-inspect-file missing expected rc=1 and empty stdout (got rc=${rc_vum_miss})")
endif()
assert_no_canary("${err_vum_miss}" "vum-visual-inspect-file missing stderr")

# ---------------------------------------------------------------------------
# 5. pop-objects-inspect-file (valid + malformed + missing)
# ---------------------------------------------------------------------------
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" pop-objects-inspect-file "${OMEGA_TEST_WORK_ROOT}/canary_objects_secret.pop"
    RESULT_VARIABLE rc_pop
    OUTPUT_VARIABLE out_pop
    ERROR_VARIABLE err_pop
    TIMEOUT 10
)
normalize_text(out_pop "${out_pop}")
normalize_text(err_pop "${err_pop}")
if(NOT rc_pop STREQUAL "0" OR NOT err_pop STREQUAL "")
    message(FATAL_ERROR "pop-objects-inspect-file failed (rc=${rc_pop}): stdout=[${out_pop}] stderr=[${err_pop}]")
endif()
assert_no_canary("${out_pop}" "pop-objects-inspect-file stdout")
string(JSON pop_schema GET "${out_pop}" schema)
string(JSON pop_npcs GET "${out_pop}" npc_spawns_decoded)
string(JSON pop_navs GET "${out_pop}" nav_nodes_decoded)
string(JSON pop_links GET "${out_pop}" nav_links_total)
string(JSON pop_boxes GET "${out_pop}" hotbox_count)
if(NOT pop_schema STREQUAL "omega_pop_objects_inspect_v1" OR
   NOT pop_npcs STREQUAL "1" OR
   NOT pop_navs STREQUAL "2" OR
   NOT pop_links STREQUAL "2" OR
   NOT pop_boxes STREQUAL "5")
    message(FATAL_ERROR "pop-objects-inspect-file JSON mismatch: ${out_pop}")
endif()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" pop-objects-inspect-file "${OMEGA_TEST_WORK_ROOT}/canary_bad_secret.pop"
    RESULT_VARIABLE rc_pop_bad
    OUTPUT_VARIABLE out_pop_bad
    ERROR_VARIABLE err_pop_bad
    TIMEOUT 10
)
if(NOT rc_pop_bad STREQUAL "2" OR NOT out_pop_bad STREQUAL "")
    message(FATAL_ERROR "pop-objects-inspect-file malformed expected rc=2 and empty stdout (got rc=${rc_pop_bad})")
endif()
assert_no_canary("${err_pop_bad}" "pop-objects-inspect-file malformed stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" pop-objects-inspect-file "${OMEGA_TEST_WORK_ROOT}/canary_missing.pop"
    RESULT_VARIABLE rc_pop_miss
    OUTPUT_VARIABLE out_pop_miss
    ERROR_VARIABLE err_pop_miss
    TIMEOUT 10
)
if(NOT rc_pop_miss STREQUAL "1" OR NOT out_pop_miss STREQUAL "")
    message(FATAL_ERROR "pop-objects-inspect-file missing expected rc=1 and empty stdout (got rc=${rc_pop_miss})")
endif()
assert_no_canary("${err_pop_miss}" "pop-objects-inspect-file missing stderr")

file(REMOVE_RECURSE "${OMEGA_TEST_WORK_ROOT}")
