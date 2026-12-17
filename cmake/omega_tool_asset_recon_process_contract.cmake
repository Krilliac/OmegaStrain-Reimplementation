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

# 6. Valid synthetic ISO9660 with GAMEDATA/MINSK/PACK.HOG (VAG + TBL) and UNKNOWN.DAT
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

def write_both16(buf, off, val):
    struct.pack_into("<H", buf, off, val)
    struct.pack_into(">H", buf, off + 2, val)

def write_both32(buf, off, val):
    struct.pack_into("<I", buf, off, val)
    struct.pack_into(">I", buf, off + 4, val)

def write_dir_rec(buf, cursor, extent_sec, data_len, is_dir, ident):
    rec_len = 33 + len(ident) + (1 if len(ident) % 2 == 0 else 0)
    buf[cursor] = rec_len
    write_both32(buf, cursor + 2, extent_sec)
    write_both32(buf, cursor + 10, data_len)
    buf[cursor + 25] = 0x02 if is_dir else 0x00
    write_both16(buf, cursor + 28, 1)
    buf[cursor + 32] = len(ident)
    buf[cursor + 33:cursor + 33 + len(ident)] = ident
    return cursor + rec_len

pack_hog = make_hog([
    ("SOUND.VAG", bytes(vag)),
    ("TABLE.TBL", bytes(tbl)),
])
unknown_dat = b"SECRET_PAYLOAD_TEXT"
iso_sec = 2048
root_sec, gd_sec, minsk_sec, unk_sec, hog_sec = 20, 21, 22, 23, 24
hog_secs = max(1, (len(pack_hog) + iso_sec - 1) // iso_sec)
vol_secs = hog_sec + hog_secs
iso = bytearray(vol_secs * iso_sec)

pvd = 16 * iso_sec
iso[pvd] = 1
iso[pvd + 1:pvd + 6] = b"CD001"
iso[pvd + 6] = 1
write_both32(iso, pvd + 80, vol_secs)
write_both16(iso, pvd + 120, 1)
write_both16(iso, pvd + 124, 1)
write_both16(iso, pvd + 128, iso_sec)
iso[pvd + 881] = 1
write_dir_rec(iso, pvd + 156, root_sec, iso_sec, True, b"\x00")

term = 17 * iso_sec
iso[term] = 0xFF
iso[term + 1:term + 6] = b"CD001"
iso[term + 6] = 1

c = root_sec * iso_sec
c = write_dir_rec(iso, c, root_sec, iso_sec, True, b"\x00")
c = write_dir_rec(iso, c, root_sec, iso_sec, True, b"\x01")
c = write_dir_rec(iso, c, unk_sec, len(unknown_dat), False, b"UNKNOWN.DAT;1")
write_dir_rec(iso, c, gd_sec, iso_sec, True, b"GAMEDATA")

c = gd_sec * iso_sec
c = write_dir_rec(iso, c, gd_sec, iso_sec, True, b"\x00")
c = write_dir_rec(iso, c, root_sec, iso_sec, True, b"\x01")
write_dir_rec(iso, c, minsk_sec, iso_sec, True, b"MINSK")

c = minsk_sec * iso_sec
c = write_dir_rec(iso, c, minsk_sec, iso_sec, True, b"\x00")
c = write_dir_rec(iso, c, gd_sec, iso_sec, True, b"\x01")
write_dir_rec(iso, c, hog_sec, len(pack_hog), False, b"PACK.HOG;1")

iso[unk_sec * iso_sec:unk_sec * iso_sec + len(unknown_dat)] = unknown_dat
iso[hog_sec * iso_sec:hog_sec * iso_sec + len(pack_hog)] = pack_hog

(root / "canary_disc_secret.iso").write_bytes(bytes(iso))
(root / "canary_corrupt_secret.iso").write_bytes(b"NOT_AN_ISO9660_IMAGE")

# 7. Valid synthetic NTSC-U game disc ISO9660 for iso-list-levels:
#    SYSTEM.CNF, SCUS_972.64, ZMEDIA/ZMOVIES.HOG (1 member),
#    GAMEDATA/MINSK/{DATA.POP,DATA.HOG,TEX.HOG,MAPTEX.HOG},
#    GAMEDATA/CANARY123/DATA.POP (incomplete non-retail)
def build_iso9660(tree):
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

    total_secs = next_sec
    img = bytearray(total_secs * iso_sec)
    pvd_off = 16 * iso_sec
    img[pvd_off] = 1
    img[pvd_off + 1:pvd_off + 6] = b"CD001"
    img[pvd_off + 6] = 1
    write_both32(img, pvd_off + 80, total_secs)
    write_both16(img, pvd_off + 120, 1)
    write_both16(img, pvd_off + 124, 1)
    write_both16(img, pvd_off + 128, iso_sec)
    img[pvd_off + 881] = 1
    write_dir_rec(img, pvd_off + 156, dirs[0]["sec"], dirs[0]["size"], True, b"\x00")

    term_off = 17 * iso_sec
    img[term_off] = 0xFF
    img[term_off + 1:term_off + 6] = b"CD001"
    img[term_off + 6] = 1

    for d in dirs:
        base = d["sec"] * iso_sec
        cur = base
        parent = dirs[d["parent"]]
        cur = write_dir_rec(img, cur, d["sec"], d["size"], True, b"\x00")
        cur = write_dir_rec(img, cur, parent["sec"], parent["size"], True, b"\x01")
        for fidx in d["files"]:
            ident = (files[fidx]["name"] + ";1").encode("ascii")
            rl = rec_len(len(ident))
            if ((cur - base) % iso_sec) + rl > iso_sec:
                cur = base + (((cur - base) + iso_sec - 1) // iso_sec) * iso_sec
            cur = write_dir_rec(img, cur, files[fidx]["sec"], len(files[fidx]["data"]), False, ident)
        for sidx in d["subdirs"]:
            ident = dirs[sidx]["name"].encode("ascii")
            rl = rec_len(len(ident))
            if ((cur - base) % iso_sec) + rl > iso_sec:
                cur = base + (((cur - base) + iso_sec - 1) // iso_sec) * iso_sec
            cur = write_dir_rec(img, cur, dirs[sidx]["sec"], dirs[sidx]["size"], True, ident)

    for f in files:
        off = f["sec"] * iso_sec
        img[off:off + len(f["data"])] = f["data"]

    return bytes(img)

empty_pop = struct.pack("<I", 70) + b"TER:" + struct.pack("<I", 0) + b"GOB:"
empty_hog = make_hog([])
zmovies_hog = make_hog([("INTRO.PSS", b"intro-movie-payload")])
game_iso = build_iso9660((
    [
        ("SYSTEM.CNF", b"BOOT2 = cdrom0:\\SCUS_972.64;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"),
        ("SCUS_972.64", b"synthetic boot placeholder"),
    ],
    [
        ("ZMEDIA", ([("ZMOVIES.HOG", zmovies_hog)], [])),
        ("GAMEDATA", (
            [],
            [
                ("MINSK", (
                    [
                        ("DATA.POP", empty_pop),
                        ("DATA.HOG", empty_hog),
                        ("TEX.HOG", empty_hog),
                        ("MAPTEX.HOG", empty_hog),
                    ],
                    [],
                )),
                ("CANARYFULL", (
                    [
                        ("DATA.POP", empty_pop),
                        ("DATA.HOG", empty_hog),
                        ("TEX.HOG", empty_hog),
                        ("MAPTEX.HOG", empty_hog),
                    ],
                    [],
                )),
                ("CANARY123", ([("DATA.POP", empty_pop)], [])),
            ],
        )),
    ],
))
(root / "canary_game_disc_secret.iso").write_bytes(game_iso)

# Independent structural inventory fixture, shared by extracted and ISO sources.
model_hog = make_hog([("CANARY_MODEL_SECRET.SKL", b"A\r\nB\r\nC  \r\nD.SKEL\r\nE\r\n\r\n   \r\nF\r\nG\r\nH\r\n")])
model_tree = (
    [("SYSTEM.CNF", b"BOOT2 = cdrom0:\\SCUS_972.64;1\r\n"),
     ("SCUS_972.64", b"synthetic boot marker")],
    [("GAMEDATA", ([], [("CANARY123", (
        [("DATA.HOG", model_hog), ("CANARY_BAD.SKM", b"invalid model")], []))]))],
)
(root / "canary_models.iso").write_bytes(build_iso9660(model_tree))
model_root = root / "canary_models_root"
def extract_tree(target, node):
    target.mkdir(parents=True, exist_ok=True)
    for name, payload in node[0]:
        (target / name).write_bytes(payload)
    for name, child in node[1]:
        extract_tree(target / name, child)
extract_tree(model_root, model_tree)

# Fixed shared scope with a valid synthetic SKA (same structural fixture as native tests).
ska = bytearray(112 + 4 * 88)
struct.pack_into("<III", ska, 0, 3, 1, 88)
struct.pack_into("<I", ska, 16, 1)
for offset in range(112, len(ska)):
    ska[offset] = (offset * 29 + 7) & 0xFF
common_hog = make_hog([("CANARY_MODEL_SECRET.SKA", bytes(ska))])
common_tree = (model_tree[0], [("GAMEDATA", ([], [
    ("COMMON", ([("SHARED.HOG", common_hog)], [])),
    ("COMMONX", ([("CANARY_BAD.SKM", b"invalid model")], [])),
]))])
(root / "canary_common.iso").write_bytes(build_iso9660(common_tree))
extract_tree(root / "canary_common_root", common_tree)
common_zero_tree = (model_tree[0], [("GAMEDATA", ([], [
    ("COMMON", ([("NOTICE.TXT", b"synthetic non-model marker")], [])),
]))])
(root / "canary_common_zero.iso").write_bytes(build_iso9660(common_zero_tree))
extract_tree(root / "canary_common_zero_root", common_zero_tree)

# Model-Name-Coverage.md: every fixed scope must contain an indexed file.
# Scope identifiers come from native/src/content/retail_level_table.cpp.
# Reuse the ten-record SKL profile above: seven eligible records, one marker,
# two blanks. Names and payloads here are generated, with no owner data.
coverage_scopes = ("COMMON", "TORONTO1", "TORONTO2", "TORONTO3", "ITALY",
                   "BELARUS1", "BELARUS2", "KYRGSTAN", "YEMEN1", "YEMEN2",
                   "MINSK", "CHECHNYA", "LORELEI", "TOKYO", "MYANMAR",
                   "ZURICH", "MNTNEGR1", "UKRAINE", "TRAINING")
coverage_skl = b"CANARY_MODEL_SECRET\r\nB\r\nC  \r\nD.SKEL\r\nE\r\n\r\n   \r\nF\r\nG\r\nH\r\n"
coverage_many = [b"CANARY_MODEL_SECRET"] * 60
coverage_many[3] = b"D.SKEL"
for case, count in (("complete", 32), ("matched", 32), ("cohort31", 31), ("single", 1),
                    ("limited", 32),
                    ("empty", 0), ("missing_common", 32),
                    ("missing_level", 32), ("malformed", 32)):
    scope_nodes = []
    for scope in coverage_scopes:
        if (case == "missing_common" and scope == "COMMON") or (
                case == "missing_level" and scope == "TRAINING"):
            continue
        members = [("CANARY_NOTICE.TXT", b"SECRET_PAYLOAD_TEXT")]
        if case == "matched":
            # Same synthetic two-chunk layout as MakeValidSkm in the
            # model-member unit tests. One shared match and a collision.
            synthetic_model = bytes([2, 3, 4, 1, 5, 2]) + bytes(154)
            if scope == "COMMON":
                members += [("CANARY_MODEL_SECRET.SKM", synthetic_model),
                            ("B.SKM", synthetic_model)]
            elif scope == "TORONTO1":
                members.append(("B.SKM", synthetic_model))
            elif scope == "TORONTO2":
                members.append(("H.SKM", synthetic_model))
        if case == "limited" and scope == "TRAINING":
            nested = make_hog([])
            for _ in range(4):
                nested = make_hog([("CANARY_NESTED.HOG", nested)])
            members.append(("CANARY_LIMIT.HOG", nested))
        if scope == "TORONTO1":
            payload = (b"\r\n".join(coverage_many) + b"\r\n"
                       if case == "single" else coverage_skl)
            members += [(f"CANARY_LIST_{index:02}.SKL", payload)
                        for index in range(count)]
            if case == "malformed":
                members.append(("CANARY_BAD.SKL", b"SECRET_PAYLOAD_TEXT"))
        scope_nodes.append((scope, (members, [])))
    coverage_tree = (model_tree[0], [("GAMEDATA", ([], scope_nodes))])
    extract_tree(root / f"canary_coverage_{case}_root", coverage_tree)
    if case in ("matched", "cohort31"):
        (root / f"canary_coverage_{case}.iso").write_bytes(build_iso9660(coverage_tree))

# Model-Stream-Coverage.md defines the VIF subset and exact arithmetic used
# here; the descriptor envelope mirrors MakeSkm in the native descriptor tests.
# These generated bytes assert framing only, never geometry semantics.
def stream_skm(chunks):
    header = bytearray((2 + 2 * len(chunks) + 15) & ~15)
    header[:2] = bytes([len(chunks), 3])
    for index, (payload, secondary) in enumerate(chunks):
        assert len(payload) % 16 == 0
        header[2 + 2 * index:4 + 2 * index] = bytes([len(payload) // 16, secondary])
    return bytes(header) + b"".join(payload for payload, _ in chunks)

# V1-32 with one element consumes eight bytes, including its zero data word.
# Two operations satisfy the minimum; remaining zero words are immediate NOPs.
stream_pair = struct.pack("<HBBI", 0, 1, 0x60, 0) * 2
stream_direct = stream_pair + bytes(48)
stream_word = bytes([0, 0, 0, 0xFF]) + stream_pair + bytes(44)
stream_block = bytes([0, 0, 0, 0xFF]) * 4 + stream_pair + bytes(32)
stream_mixed = stream_skm([(stream_direct, 1), (stream_word, 1),
                          (stream_block, 1), (stream_direct, 2)])
stream_no_match = stream_skm([(bytes(64), 1)])
stream_repeated = stream_skm([(stream_direct, 1)] * 61)
for case in ("complete", "nonmatch", "single", "malformed"):
    scope_nodes = []
    for scope in coverage_scopes:
        members = [("CANARY_NOTICE.TXT", b"SECRET_PAYLOAD_TEXT")]
        if scope == "TORONTO1":
            payload = stream_no_match if case == "nonmatch" else stream_mixed
            models = [(f"CANARY_STREAM_{index:02}.sKm", payload) for index in range(32)]
            if case == "single":
                models = [("CANARY_REPEATED.SKM", stream_repeated)]
            members.append(("CANARY_OUTER.HOG", make_hog([
                ("CANARY_INNER.HOG", make_hog(models))])))
            # Other families and non-final suffixes must not become trials.
            members += [("CANARY_BAD.SKL", b"SECRET_PAYLOAD_TEXT"),
                        ("CANARY_BAD.SKA", b"SECRET_PAYLOAD_TEXT"),
                        ("CANARY_BAD.SKM.TXT", b"SECRET_PAYLOAD_TEXT")]
        if case == "malformed" and scope == "TRAINING":
            # Fail after earlier scopes contributed: partial counts stay private.
            members.append(("CANARY_BAD.SKM", b"SECRET_PAYLOAD_TEXT"))
        scope_nodes.append((scope, (members, [])))
    stream_tree = (model_tree[0], [("GAMEDATA", ([], scope_nodes))])
    extract_tree(root / f"canary_stream_{case}_root", stream_tree)
    (root / f"canary_stream_{case}.iso").write_bytes(build_iso9660(stream_tree))

# Model-Array-Coverage.md supplies the signed little-endian lanes, equal
# length and secondary+2 rules. Model-Stream-Coverage.md supplies command
# 0x69 (3x16), 0x65 (2x16), word padding and NOP framing. These chosen rows
# have nonzero cross product (0, 0, 12) and determinant 30 at indices 0..2.
array_pair = bytearray(struct.pack("<HBB", 0, 3, 0x69))
array_pair.extend(struct.pack("<9h", 1, 2, 3, 4, 2, 3, 1, 6, 3))
array_pair.extend(bytes(2))  # 18 inline bytes rounded to a word.
array_pair.extend(struct.pack("<HBB", 0, 3, 0x65))
array_pair.extend(struct.pack("<6h", 2, 3, 7, 3, 2, 9))
# Satisfy the descriptor's four-block minimum as well as block alignment.
array_pair.extend(bytes(max(64, (len(array_pair) + 15) & ~15) - len(array_pair)))
array_positive = stream_skm([(bytes(array_pair), 1)])
array_mixed = stream_skm([(bytes(array_pair), 1), (bytes(64), 1)])
array_repeated = stream_skm([(bytes(array_pair), 1)] * 61)
for case in ("complete", "cohort31", "single", "small_outcome", "empty",
             "malformed", "missing_common", "missing_level", "limited"):
    scope_nodes = []
    for scope in coverage_scopes:
        if (case == "missing_common" and scope == "COMMON") or (
                case == "missing_level" and scope == "TRAINING"):
            continue
        members = [("CANARY_NOTICE.TXT", b"SECRET_PAYLOAD_TEXT")]
        if scope == "TORONTO1" and case != "empty":
            payload = array_mixed if case == "complete" else array_positive
            count = 31 if case == "cohort31" else 32
            models = [(f"CANARY_ARRAY_{index:02}.sKm", payload) for index in range(count)]
            if case == "single":
                models = [("CANARY_REPEATED.SKM", array_repeated)]
            elif case == "small_outcome":
                # Overall 33 members is sufficient, but this outcome has only one.
                models.append(("CANARY_RARE.SKM", stream_no_match))
            members.append(("CANARY_OUTER.HOG", make_hog([
                ("CANARY_INNER.HOG", make_hog(models))])))
            members += [("CANARY_BAD.SKL", b"SECRET_PAYLOAD_TEXT"),
                        ("CANARY_BAD.SKA", b"SECRET_PAYLOAD_TEXT"),
                        ("CANARY_BAD.SKM.TXT", b"SECRET_PAYLOAD_TEXT")]
        if scope == "TRAINING" and case == "malformed":
            members.append(("CANARY_BAD.SKM", b"SECRET_PAYLOAD_TEXT"))
        if scope == "TRAINING" and case == "limited":
            nested = make_hog([])
            for _ in range(4):
                nested = make_hog([("CANARY_NESTED.HOG", nested)])
            members.append(("CANARY_LIMIT.HOG", nested))
        scope_nodes.append((scope, (members, [])))
    array_tree = (model_tree[0], [("GAMEDATA", ([], scope_nodes))])
    extract_tree(root / f"canary_array_{case}_root", array_tree)
    (root / f"canary_array_{case}.iso").write_bytes(build_iso9660(array_tree))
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
    foreach(needle IN ITEMS "canary_" "CANARY123" "CANARYFULL" "CANARY_MODEL_SECRET" "SECRET_PAYLOAD_TEXT" "${OMEGA_TEST_WORK_ROOT}")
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

# ---------------------------------------------------------------------------
# 6. export-ooscene-glb on samples/sdk6/training_courtyard.ooscene +
#    vum-visual-export-glb (BuildLevelVisualPreviewBatch) + error & junction cases
# ---------------------------------------------------------------------------
get_filename_component(OMEGA_REPO_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(sample_scene "${OMEGA_REPO_ROOT}/samples/sdk6/training_courtyard.ooscene")
if(NOT EXISTS "${sample_scene}")
    message(FATAL_ERROR "missing SDK-6 sample scene: ${sample_scene}")
endif()

set(verify_textured_glbs_script "${OMEGA_TEST_WORK_ROOT}/verify_textured_glbs.py")
file(WRITE "${verify_textured_glbs_script}" [=[
import json, pathlib, struct, sys, zlib

out_dir = pathlib.Path(sys.argv[1])
expected_count = int(sys.argv[2])

entries = sorted(p.name for p in out_dir.iterdir())
expected_names = [f"mesh_{i:04d}.glb" for i in range(expected_count)]
assert entries == expected_names, f"unexpected files in {out_dir}: {entries} != {expected_names}"

def check_no_uri(obj):
    if isinstance(obj, dict):
        assert "uri" not in obj, "GLB JSON must not contain external uri"
        for v in obj.values():
            check_no_uri(v)
    elif isinstance(obj, list):
        for v in obj:
            check_no_uri(v)

for name in expected_names:
    data = (out_dir / name).read_bytes()
    assert len(data) >= 28 and len(data) % 4 == 0, f"{name}: bad total size {len(data)}"
    magic, version, total_len = struct.unpack_from("<4sII", data, 0)
    assert magic == b"glTF" and version == 2 and total_len == len(data), f"{name}: bad GLB header"

    json_len, json_type = struct.unpack_from("<I4s", data, 12)
    assert json_type == b"JSON" and json_len > 0 and json_len % 4 == 0, f"{name}: bad JSON chunk"
    doc = json.loads(data[20:20 + json_len].decode("utf-8"))
    check_no_uri(doc)
    assert doc["asset"]["version"] == "2.0", f"{name}: wrong glTF version"
    prim = doc["meshes"][0]["primitives"][0]
    assert "POSITION" in prim["attributes"] and "TEXCOORD_0" in prim["attributes"], f"{name}: missing attributes"
    assert doc["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"]["index"] == 0, f"{name}: missing baseColorTexture"
    img = doc["images"][0]
    assert img["mimeType"] == "image/png", f"{name}: unexpected image mimeType"
    img_bv = doc["bufferViews"][img["bufferView"]]
    assert "target" not in img_bv, f"{name}: image bufferView must not set target"

    bin_off = 20 + json_len
    bin_len, bin_type = struct.unpack_from("<I4s", data, bin_off)
    assert bin_type == b"BIN\x00" and bin_len % 4 == 0 and bin_off + 8 + bin_len == len(data), f"{name}: bad BIN chunk"
    bin_bytes = data[bin_off + 8:bin_off + 8 + bin_len]

    png_off = img_bv.get("byteOffset", 0)
    png_len = img_bv["byteLength"]
    png = bin_bytes[png_off:png_off + png_len]
    assert png[:8] == b"\x89PNG\r\n\x1a\n", f"{name}: missing PNG signature"
    pos = 8
    seen_ihdr = seen_idat = seen_iend = False
    while pos < len(png):
        clen = struct.unpack_from(">I", png, pos)[0]
        ctype = png[pos + 4:pos + 8]
        cpayload = png[pos + 8:pos + 8 + clen]
        stored_crc = struct.unpack_from(">I", png, pos + 8 + clen)[0]
        calc_crc = zlib.crc32(png[pos + 4:pos + 8 + clen]) & 0xFFFFFFFF
        assert stored_crc == calc_crc, f"{name}: PNG CRC32 mismatch in {ctype!r}"
        if ctype == b"IHDR":
            w, h, bd, ct = struct.unpack_from(">IIBB", cpayload, 0)
            assert (w, h, bd, ct) == (16, 16, 8, 6), f"{name}: unexpected IHDR {(w, h, bd, ct)}"
            seen_ihdr = True
        elif ctype == b"IDAT":
            seen_idat = True
        elif ctype == b"IEND":
            assert clen == 0
            seen_iend = True
        pos += 12 + clen
    assert seen_ihdr and seen_idat and seen_iend and pos == len(png), f"{name}: incomplete PNG chunks"
]=])

set(ooscene_glb_dir "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" export-ooscene-glb "${sample_scene}" --out-dir "${ooscene_glb_dir}"
    RESULT_VARIABLE rc_ooscene
    OUTPUT_VARIABLE out_ooscene
    ERROR_VARIABLE err_ooscene
    TIMEOUT 15
)
normalize_text(out_ooscene "${out_ooscene}")
normalize_text(err_ooscene "${err_ooscene}")
if(NOT rc_ooscene STREQUAL "0" OR NOT err_ooscene STREQUAL "")
    message(FATAL_ERROR "export-ooscene-glb failed (rc=${rc_ooscene}): stdout=[${out_ooscene}] stderr=[${err_ooscene}]")
endif()
assert_no_canary("${out_ooscene}" "export-ooscene-glb stdout")
assert_no_canary("${err_ooscene}" "export-ooscene-glb stderr")
string(FIND "${out_ooscene}" "training_courtyard" leak_ooscene_name)
if(NOT leak_ooscene_name EQUAL -1)
    message(FATAL_ERROR "export-ooscene-glb stdout leaked source filename: ${out_ooscene}")
endif()

string(JSON oo_schema GET "${out_ooscene}" schema)
string(JSON oo_meshes GET "${out_ooscene}" exported_meshes)
string(JSON oo_skip GET "${out_ooscene}" skipped_chunks)
string(JSON oo_tw GET "${out_ooscene}" texture_width)
string(JSON oo_th GET "${out_ooscene}" texture_height)
# training_courtyard has 11 SpatialMesh + 2 MonoPcm16 (+ 1 optional SceneManifest
# metadata chunk when compiled with SceneManifest support), so skipped_chunks is 2 or 3.
if(NOT oo_schema STREQUAL "omega_ooscene_glb_export_v1" OR
   NOT oo_meshes STREQUAL "11" OR
   (NOT oo_skip STREQUAL "2" AND NOT oo_skip STREQUAL "3") OR
   NOT oo_tw STREQUAL "16" OR
   NOT oo_th STREQUAL "16")
    message(FATAL_ERROR "export-ooscene-glb JSON mismatch: ${out_ooscene}")
endif()

execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_textured_glbs_script}" "${ooscene_glb_dir}" "11"
    RESULT_VARIABLE rc_verify_oo
    OUTPUT_VARIABLE out_verify_oo
    ERROR_VARIABLE err_verify_oo
)
if(NOT rc_verify_oo STREQUAL "0")
    message(FATAL_ERROR "export-ooscene-glb GLB+PNG verification failed: ${out_verify_oo}\n${err_verify_oo}")
endif()

# Malformed OOSCENE1 fails with rc=2, empty stdout, zero canary leak, and does not create out-dir.
set(bad_ooscene "${OMEGA_TEST_WORK_ROOT}/canary_bad_scene.ooscene")
set(bad_ooscene_dir "${OMEGA_TEST_WORK_ROOT}/canary_bad_ooscene_out")
file(WRITE "${bad_ooscene}" "OOSCENE1\nfloor ok -1 -1 1 1 0\nbogus_directive canary_token 1 2 3\n")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" export-ooscene-glb "${bad_ooscene}" --out-dir "${bad_ooscene_dir}"
    RESULT_VARIABLE rc_oo_bad
    OUTPUT_VARIABLE out_oo_bad
    ERROR_VARIABLE err_oo_bad
    TIMEOUT 10
)
if(NOT rc_oo_bad STREQUAL "2" OR NOT out_oo_bad STREQUAL "")
    message(FATAL_ERROR "export-ooscene-glb malformed expected rc=2 and empty stdout (got rc=${rc_oo_bad})")
endif()
if(EXISTS "${bad_ooscene_dir}")
    message(FATAL_ERROR "export-ooscene-glb must not create output directory on parse failure")
endif()
assert_no_canary("${err_oo_bad}" "export-ooscene-glb malformed stderr")

# Bad usage returns rc=64 with empty stdout.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" export-ooscene-glb "${sample_scene}" --bogus "${ooscene_glb_dir}"
    RESULT_VARIABLE rc_oo_usage
    OUTPUT_VARIABLE out_oo_usage
    ERROR_VARIABLE err_oo_usage
    TIMEOUT 10
)
if(NOT rc_oo_usage STREQUAL "64" OR NOT out_oo_usage STREQUAL "")
    message(FATAL_ERROR "export-ooscene-glb bad flag expected rc=64 and empty stdout (got rc=${rc_oo_usage})")
endif()

# vum-visual-export-glb bridges DecodeVumVisualGeometry -> BuildLevelVisualPreviewBatch -> textured GLB.
set(vum_glb_dir "${OMEGA_TEST_WORK_ROOT}/canary_vum_glb_out")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" vum-visual-export-glb "${OMEGA_TEST_WORK_ROOT}/canary_visual_secret.vum" --out-dir "${vum_glb_dir}"
    RESULT_VARIABLE rc_vum_exp
    OUTPUT_VARIABLE out_vum_exp
    ERROR_VARIABLE err_vum_exp
    TIMEOUT 15
)
normalize_text(out_vum_exp "${out_vum_exp}")
normalize_text(err_vum_exp "${err_vum_exp}")
if(NOT rc_vum_exp STREQUAL "0" OR NOT err_vum_exp STREQUAL "")
    message(FATAL_ERROR "vum-visual-export-glb failed (rc=${rc_vum_exp}): stdout=[${out_vum_exp}] stderr=[${err_vum_exp}]")
endif()
assert_no_canary("${out_vum_exp}" "vum-visual-export-glb stdout")
assert_no_canary("${err_vum_exp}" "vum-visual-export-glb stderr")

string(JSON ve_schema GET "${out_vum_exp}" schema)
string(JSON ve_prov GET "${out_vum_exp}" provisional)
string(JSON ve_cells GET "${out_vum_exp}" cells_processed)
string(JSON ve_meshes GET "${out_vum_exp}" exported_meshes)
string(JSON ve_verts GET "${out_vum_exp}" total_vertices)
string(JSON ve_tris GET "${out_vum_exp}" total_triangles)
if(NOT ve_schema STREQUAL "omega_vum_visual_glb_export_v1" OR
   (NOT ve_prov STREQUAL "ON" AND NOT ve_prov STREQUAL "true") OR
   NOT ve_cells STREQUAL "1" OR
   NOT ve_meshes STREQUAL "1" OR
   NOT ve_verts STREQUAL "4" OR
   NOT ve_tris STREQUAL "2")
    message(FATAL_ERROR "vum-visual-export-glb JSON mismatch: ${out_vum_exp}")
endif()

execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${verify_textured_glbs_script}" "${vum_glb_dir}" "1"
    RESULT_VARIABLE rc_verify_vum
    OUTPUT_VARIABLE out_verify_vum
    ERROR_VARIABLE err_verify_vum
)
if(NOT rc_verify_vum STREQUAL "0")
    message(FATAL_ERROR "vum-visual-export-glb GLB+PNG verification failed: ${out_verify_vum}\n${err_verify_vum}")
endif()

# Malformed VUM fails with rc=2, empty stdout, and does not create out-dir.
set(bad_vum_dir "${OMEGA_TEST_WORK_ROOT}/canary_bad_vum_out")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" vum-visual-export-glb "${OMEGA_TEST_WORK_ROOT}/canary_bad_secret.vum" --out-dir "${bad_vum_dir}"
    RESULT_VARIABLE rc_vum_exp_bad
    OUTPUT_VARIABLE out_vum_exp_bad
    ERROR_VARIABLE err_vum_exp_bad
    TIMEOUT 10
)
if(NOT rc_vum_exp_bad STREQUAL "2" OR NOT out_vum_exp_bad STREQUAL "")
    message(FATAL_ERROR "vum-visual-export-glb malformed expected rc=2 and empty stdout (got rc=${rc_vum_exp_bad})")
endif()
if(EXISTS "${bad_vum_dir}")
    message(FATAL_ERROR "vum-visual-export-glb must not create output directory on decode failure")
endif()
assert_no_canary("${err_vum_exp_bad}" "vum-visual-export-glb malformed stderr")

# Ancestor junction/symlink rejection on input and --out-dir for export-ooscene-glb and vum-visual-export-glb.
set(link_script "${OMEGA_TEST_WORK_ROOT}/make_link.py")
file(WRITE "${link_script}" [=[
import os, pathlib, subprocess, sys
link_path = pathlib.Path(sys.argv[1])
target_path = pathlib.Path(sys.argv[2])
if os.name == "nt":
    res = subprocess.run(["cmd", "/c", "mklink", "/J", str(link_path), str(target_path)],
                         capture_output=True, text=True)
    sys.exit(res.returncode)
else:
    os.symlink(target_path, link_path, target_is_directory=True)
]=])
set(junc_target "${OMEGA_TEST_WORK_ROOT}/canary_junc_target")
set(junc_dir "${OMEGA_TEST_WORK_ROOT}/canary_junc_link")
file(MAKE_DIRECTORY "${junc_target}/nested_child")
file(COPY_FILE "${sample_scene}" "${junc_target}/nested_child/canary_scene.ooscene")
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${link_script}" "${junc_dir}" "${junc_target}"
    RESULT_VARIABLE junc_rc
)
if(NOT junc_rc STREQUAL "0")
    message(FATAL_ERROR "failed creating test junction/symlink (rc=${junc_rc})")
endif()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" export-ooscene-glb "${junc_dir}/nested_child/canary_scene.ooscene" --out-dir "${OMEGA_TEST_WORK_ROOT}/canary_junc_in_out"
    RESULT_VARIABLE rc_junc_in
    OUTPUT_VARIABLE out_junc_in
    ERROR_VARIABLE err_junc_in
    TIMEOUT 10
)
if(NOT rc_junc_in STREQUAL "1" OR NOT out_junc_in STREQUAL "")
    message(FATAL_ERROR "export-ooscene-glb must reject ancestor junction input with rc=1 (got rc=${rc_junc_in})")
endif()
assert_no_canary("${err_junc_in}" "export-ooscene-glb junction input stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" export-ooscene-glb "${sample_scene}" --out-dir "${junc_dir}/nested_child/new_glb_out"
    RESULT_VARIABLE rc_junc_out
    OUTPUT_VARIABLE out_junc_out
    ERROR_VARIABLE err_junc_out
    TIMEOUT 10
)
if(NOT rc_junc_out STREQUAL "1" OR NOT out_junc_out STREQUAL "")
    message(FATAL_ERROR "export-ooscene-glb must reject ancestor junction --out-dir with rc=1 (got rc=${rc_junc_out})")
endif()
assert_no_canary("${err_junc_out}" "export-ooscene-glb junction output stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" vum-visual-export-glb "${OMEGA_TEST_WORK_ROOT}/canary_visual_secret.vum" --out-dir "${junc_dir}/nested_child/new_vum_out"
    RESULT_VARIABLE rc_vum_junc
    OUTPUT_VARIABLE out_vum_junc
    ERROR_VARIABLE err_vum_junc
    TIMEOUT 10
)
if(NOT rc_vum_junc STREQUAL "1" OR NOT out_vum_junc STREQUAL "")
    message(FATAL_ERROR "vum-visual-export-glb must reject ancestor junction --out-dir with rc=1 (got rc=${rc_vum_junc})")
endif()
assert_no_canary("${err_vum_junc}" "vum-visual-export-glb junction output stderr")

# Parent-traversal ("..") rejection on input and --out-dir (Wave 6 review IMPORTANT #3).
set(dotdot_in_out "${OMEGA_TEST_WORK_ROOT}/canary_dotdot_in_out")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" export-ooscene-glb "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_bad_scene.ooscene" --out-dir "${dotdot_in_out}"
    RESULT_VARIABLE rc_dotdot_in
    OUTPUT_VARIABLE out_dotdot_in
    ERROR_VARIABLE err_dotdot_in
    TIMEOUT 10
)
if(NOT rc_dotdot_in STREQUAL "1" OR NOT out_dotdot_in STREQUAL "")
    message(FATAL_ERROR "export-ooscene-glb must reject '..' input path with rc=1 (got rc=${rc_dotdot_in})")
endif()
if(EXISTS "${dotdot_in_out}")
    message(FATAL_ERROR "export-ooscene-glb must not create output directory when '..' input path is rejected")
endif()
assert_no_canary("${err_dotdot_in}" "export-ooscene-glb dotdot input stderr")

set(dotdot_out_target "${OMEGA_TEST_WORK_ROOT}/canary_dotdot_out_dir")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" export-ooscene-glb "${sample_scene}" --out-dir "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_dotdot_out_dir"
    RESULT_VARIABLE rc_dotdot_out
    OUTPUT_VARIABLE out_dotdot_out
    ERROR_VARIABLE err_dotdot_out
    TIMEOUT 10
)
if(NOT rc_dotdot_out STREQUAL "1" OR NOT out_dotdot_out STREQUAL "")
    message(FATAL_ERROR "export-ooscene-glb must reject '..' --out-dir with rc=1 (got rc=${rc_dotdot_out})")
endif()
if(EXISTS "${dotdot_out_target}")
    message(FATAL_ERROR "export-ooscene-glb must not create '..' output directory")
endif()
assert_no_canary("${err_dotdot_out}" "export-ooscene-glb dotdot output stderr")

set(dotdot_vum_out "${OMEGA_TEST_WORK_ROOT}/canary_dotdot_vum_out")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" vum-visual-export-glb "${OMEGA_TEST_WORK_ROOT}/canary_vum_glb_out/../canary_visual_secret.vum" --out-dir "${dotdot_vum_out}"
    RESULT_VARIABLE rc_dotdot_vum
    OUTPUT_VARIABLE out_dotdot_vum
    ERROR_VARIABLE err_dotdot_vum
    TIMEOUT 10
)
if(NOT rc_dotdot_vum STREQUAL "1" OR NOT out_dotdot_vum STREQUAL "")
    message(FATAL_ERROR "vum-visual-export-glb must reject '..' input path with rc=1 (got rc=${rc_dotdot_vum})")
endif()
if(EXISTS "${dotdot_vum_out}")
    message(FATAL_ERROR "vum-visual-export-glb must not create output directory when '..' input path is rejected")
endif()
assert_no_canary("${err_dotdot_vum}" "vum-visual-export-glb dotdot input stderr")

# ---------------------------------------------------------------------------
# 7. inspect-ooscene on research_facility.ooscene, training_courtyard.ooscene,
#    malformed scene, '..' traversal, junction ancestor, and bad usage
# ---------------------------------------------------------------------------
set(research_scene "${OMEGA_REPO_ROOT}/samples/sdk6/research_facility.ooscene")
if(NOT EXISTS "${research_scene}")
    message(FATAL_ERROR "missing SDK-6 sample scene: ${research_scene}")
endif()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" inspect-ooscene "${research_scene}"
    RESULT_VARIABLE rc_insp_rf
    OUTPUT_VARIABLE out_insp_rf
    ERROR_VARIABLE err_insp_rf
    TIMEOUT 10
)
normalize_text(out_insp_rf "${out_insp_rf}")
normalize_text(err_insp_rf "${err_insp_rf}")
if(NOT rc_insp_rf STREQUAL "0" OR NOT err_insp_rf STREQUAL "")
    message(FATAL_ERROR "inspect-ooscene research_facility failed (rc=${rc_insp_rf}): stdout=[${out_insp_rf}] stderr=[${err_insp_rf}]")
endif()
assert_no_canary("${out_insp_rf}" "inspect-ooscene research_facility stdout")
string(FIND "${out_insp_rf}" "research_facility" leak_rf_name)
if(NOT leak_rf_name EQUAL -1)
    message(FATAL_ERROR "inspect-ooscene stdout leaked source filename: ${out_insp_rf}")
endif()

string(JSON rf_ver GET "${out_insp_rf}" schema_version)
string(JSON rf_cmd GET "${out_insp_rf}" command)
string(JSON rf_boxes GET "${out_insp_rf}" boxes)
string(JSON rf_floors GET "${out_insp_rf}" floors)
string(JSON rf_ramps GET "${out_insp_rf}" ramps)
string(JSON rf_covers GET "${out_insp_rf}" covers)
string(JSON rf_objectives GET "${out_insp_rf}" objectives)
string(JSON rf_patrols GET "${out_insp_rf}" patrols)
string(JSON rf_triggers GET "${out_insp_rf}" triggers)
string(JSON rf_waypoints GET "${out_insp_rf}" waypoints)
string(JSON rf_tones GET "${out_insp_rf}" tones)
string(JSON rf_has_spawn GET "${out_insp_rf}" has_spawn)
string(JSON rf_max_phase GET "${out_insp_rf}" max_phase)
string(JSON rf_req_obj GET "${out_insp_rf}" required_objectives)
if(NOT rf_ver STREQUAL "1" OR
   NOT rf_cmd STREQUAL "inspect-ooscene" OR
   NOT rf_boxes STREQUAL "7" OR
   NOT rf_floors STREQUAL "3" OR
   NOT rf_ramps STREQUAL "2" OR
   NOT rf_covers STREQUAL "6" OR
   NOT rf_objectives STREQUAL "5" OR
   NOT rf_patrols STREQUAL "3" OR
   NOT rf_triggers STREQUAL "4" OR
   NOT rf_waypoints STREQUAL "2" OR
   NOT rf_tones STREQUAL "3" OR
   (NOT rf_has_spawn STREQUAL "ON" AND NOT rf_has_spawn STREQUAL "true") OR
   NOT rf_max_phase STREQUAL "3" OR
   NOT rf_req_obj STREQUAL "4")
    message(FATAL_ERROR "inspect-ooscene research_facility JSON mismatch: ${out_insp_rf}")
endif()

# Verify training_courtyard.ooscene (zero objectives -> max_phase=0, required_objectives=0).
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" inspect-ooscene "${sample_scene}"
    RESULT_VARIABLE rc_insp_tc
    OUTPUT_VARIABLE out_insp_tc
    ERROR_VARIABLE err_insp_tc
    TIMEOUT 10
)
normalize_text(out_insp_tc "${out_insp_tc}")
normalize_text(err_insp_tc "${err_insp_tc}")
if(NOT rc_insp_tc STREQUAL "0" OR NOT err_insp_tc STREQUAL "")
    message(FATAL_ERROR "inspect-ooscene training_courtyard failed (rc=${rc_insp_tc})")
endif()
string(JSON tc_obj GET "${out_insp_tc}" objectives)
string(JSON tc_max_phase GET "${out_insp_tc}" max_phase)
string(JSON tc_req GET "${out_insp_tc}" required_objectives)
if(NOT tc_obj STREQUAL "0" OR NOT tc_max_phase STREQUAL "0" OR NOT tc_req STREQUAL "0")
    message(FATAL_ERROR "inspect-ooscene training_courtyard objective counts mismatch: ${out_insp_tc}")
endif()

# Malformed scene returns rc=2, empty stdout, zero canary leak.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" inspect-ooscene "${bad_ooscene}"
    RESULT_VARIABLE rc_insp_bad
    OUTPUT_VARIABLE out_insp_bad
    ERROR_VARIABLE err_insp_bad
    TIMEOUT 10
)
if(NOT rc_insp_bad STREQUAL "2" OR NOT out_insp_bad STREQUAL "")
    message(FATAL_ERROR "inspect-ooscene malformed expected rc=2 and empty stdout (got rc=${rc_insp_bad})")
endif()
assert_no_canary("${err_insp_bad}" "inspect-ooscene malformed stderr")

# '..' traversal returns rc=1, empty stdout, zero canary leak.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" inspect-ooscene "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_bad_scene.ooscene"
    RESULT_VARIABLE rc_insp_dotdot
    OUTPUT_VARIABLE out_insp_dotdot
    ERROR_VARIABLE err_insp_dotdot
    TIMEOUT 10
)
if(NOT rc_insp_dotdot STREQUAL "1" OR NOT out_insp_dotdot STREQUAL "")
    message(FATAL_ERROR "inspect-ooscene must reject '..' path with rc=1 (got rc=${rc_insp_dotdot})")
endif()
assert_no_canary("${err_insp_dotdot}" "inspect-ooscene dotdot stderr")

# Ancestor junction/symlink returns rc=1, empty stdout, zero canary leak.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" inspect-ooscene "${junc_dir}/nested_child/canary_scene.ooscene"
    RESULT_VARIABLE rc_insp_junc
    OUTPUT_VARIABLE out_insp_junc
    ERROR_VARIABLE err_insp_junc
    TIMEOUT 10
)
if(NOT rc_insp_junc STREQUAL "1" OR NOT out_insp_junc STREQUAL "")
    message(FATAL_ERROR "inspect-ooscene must reject ancestor junction with rc=1 (got rc=${rc_insp_junc})")
endif()
assert_no_canary("${err_insp_junc}" "inspect-ooscene junction stderr")

# Extra argument returns rc=64 with empty stdout.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" inspect-ooscene "${research_scene}" --extra
    RESULT_VARIABLE rc_insp_usage
    OUTPUT_VARIABLE out_insp_usage
    ERROR_VARIABLE err_insp_usage
    TIMEOUT 10
)
if(NOT rc_insp_usage STREQUAL "64" OR NOT out_insp_usage STREQUAL "")
    message(FATAL_ERROR "inspect-ooscene extra arg expected rc=64 and empty stdout (got rc=${rc_insp_usage})")
endif()

# ---------------------------------------------------------------------------
# 8. validate-glb on textured GLB, flat GLB, corrupt GLB, missing, '..'
#    traversal, ancestor junction, and bad usage
# ---------------------------------------------------------------------------
# 8a. Valid textured GLB exported from training_courtyard.ooscene.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" validate-glb "${ooscene_glb_dir}/mesh_0000.glb"
    RESULT_VARIABLE rc_vglb_tex
    OUTPUT_VARIABLE out_vglb_tex
    ERROR_VARIABLE err_vglb_tex
    TIMEOUT 10
)
normalize_text(out_vglb_tex "${out_vglb_tex}")
normalize_text(err_vglb_tex "${err_vglb_tex}")
if(NOT rc_vglb_tex STREQUAL "0" OR NOT err_vglb_tex STREQUAL "")
    message(FATAL_ERROR "validate-glb textured failed (rc=${rc_vglb_tex}): stdout=[${out_vglb_tex}] stderr=[${err_vglb_tex}]")
endif()
assert_no_canary("${out_vglb_tex}" "validate-glb textured stdout")
string(JSON vgt_ver GET "${out_vglb_tex}" schema_version)
string(JSON vgt_cmd GET "${out_vglb_tex}" command)
string(JSON vgt_valid GET "${out_vglb_tex}" valid)
string(JSON vgt_verts GET "${out_vglb_tex}" vertex_count)
string(JSON vgt_tris GET "${out_vglb_tex}" triangle_count)
string(JSON vgt_bmin_len LENGTH "${out_vglb_tex}" bounds_min)
string(JSON vgt_bmax_len LENGTH "${out_vglb_tex}" bounds_max)
if(NOT vgt_ver STREQUAL "1" OR
   NOT vgt_cmd STREQUAL "validate-glb" OR
   (NOT vgt_valid STREQUAL "ON" AND NOT vgt_valid STREQUAL "true") OR
   vgt_verts LESS 3 OR
   vgt_tris LESS 1 OR
   NOT vgt_bmin_len STREQUAL "3" OR
   NOT vgt_bmax_len STREQUAL "3")
    message(FATAL_ERROR "validate-glb textured JSON mismatch: ${out_vglb_tex}")
endif()

# 8b. Valid flat (untextured) GLB synthesized on disk.
set(flat_glb_script "${OMEGA_TEST_WORK_ROOT}/make_flat_glb.py")
file(WRITE "${flat_glb_script}" [=[
import json, pathlib, struct, sys

out_path = pathlib.Path(sys.argv[1])
bin_data = bytearray()
for v in ((-1.0, 0.0, 0.0), (2.0, 0.0, 0.0), (0.5, 3.0, 1.5)):
    bin_data.extend(struct.pack("<3f", *v))
bin_data.extend(struct.pack("<3I", 0, 1, 2))
doc = {
    "asset": {"version": "2.0"},
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1, "mode": 4}]}],
    "buffers": [{"byteLength": len(bin_data)}],
    "bufferViews": [
        {"buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962},
        {"buffer": 0, "byteOffset": 36, "byteLength": 12, "target": 34963},
    ],
    "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
        {"bufferView": 1, "componentType": 5125, "count": 3, "type": "SCALAR"},
    ],
}
json_bytes = json.dumps(doc).encode("utf-8")
while len(json_bytes) % 4 != 0:
    json_bytes += b" "
while len(bin_data) % 4 != 0:
    bin_data.append(0)
total = 12 + 8 + len(json_bytes) + 8 + len(bin_data)
glb = bytearray()
glb.extend(struct.pack("<4sII", b"glTF", 2, total))
glb.extend(struct.pack("<I4s", len(json_bytes), b"JSON"))
glb.extend(json_bytes)
glb.extend(struct.pack("<I4s", len(bin_data), b"BIN\x00"))
glb.extend(bin_data)
out_path.write_bytes(bytes(glb))
]=])
set(flat_glb_path "${OMEGA_TEST_WORK_ROOT}/canary_flat_secret.glb")
execute_process(
    COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B "${flat_glb_script}" "${flat_glb_path}"
    RESULT_VARIABLE rc_mk_flat
)
if(NOT rc_mk_flat STREQUAL "0")
    message(FATAL_ERROR "failed creating synthetic flat GLB fixture (rc=${rc_mk_flat})")
endif()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" validate-glb "${flat_glb_path}"
    RESULT_VARIABLE rc_vglb_flat
    OUTPUT_VARIABLE out_vglb_flat
    ERROR_VARIABLE err_vglb_flat
    TIMEOUT 10
)
normalize_text(out_vglb_flat "${out_vglb_flat}")
normalize_text(err_vglb_flat "${err_vglb_flat}")
if(NOT rc_vglb_flat STREQUAL "0" OR NOT err_vglb_flat STREQUAL "")
    message(FATAL_ERROR "validate-glb flat failed (rc=${rc_vglb_flat}): stdout=[${out_vglb_flat}] stderr=[${err_vglb_flat}]")
endif()
assert_no_canary("${out_vglb_flat}" "validate-glb flat stdout")
string(JSON vgf_verts GET "${out_vglb_flat}" vertex_count)
string(JSON vgf_tris GET "${out_vglb_flat}" triangle_count)
if(NOT vgf_verts STREQUAL "3" OR NOT vgf_tris STREQUAL "1")
    message(FATAL_ERROR "validate-glb flat count mismatch: ${out_vglb_flat}")
endif()

# 8c. Corrupt GLB fails with rc=2, empty stdout, zero canary leak.
set(corrupt_glb_path "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_secret.glb")
file(WRITE "${corrupt_glb_path}" "NOT_A_VALID_GLB_CONTAINER")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" validate-glb "${corrupt_glb_path}"
    RESULT_VARIABLE rc_vglb_bad
    OUTPUT_VARIABLE out_vglb_bad
    ERROR_VARIABLE err_vglb_bad
    TIMEOUT 10
)
if(NOT rc_vglb_bad STREQUAL "2" OR NOT out_vglb_bad STREQUAL "")
    message(FATAL_ERROR "validate-glb corrupt expected rc=2 and empty stdout (got rc=${rc_vglb_bad})")
endif()
assert_no_canary("${err_vglb_bad}" "validate-glb corrupt stderr")

# 8d. Missing GLB fails with rc=1, empty stdout, zero canary leak.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" validate-glb "${OMEGA_TEST_WORK_ROOT}/canary_missing_secret.glb"
    RESULT_VARIABLE rc_vglb_miss
    OUTPUT_VARIABLE out_vglb_miss
    ERROR_VARIABLE err_vglb_miss
    TIMEOUT 10
)
if(NOT rc_vglb_miss STREQUAL "1" OR NOT out_vglb_miss STREQUAL "")
    message(FATAL_ERROR "validate-glb missing expected rc=1 and empty stdout (got rc=${rc_vglb_miss})")
endif()
assert_no_canary("${err_vglb_miss}" "validate-glb missing stderr")

# 8e. '..' traversal fails with rc=1, empty stdout, zero canary leak.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" validate-glb "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_flat_secret.glb"
    RESULT_VARIABLE rc_vglb_dotdot
    OUTPUT_VARIABLE out_vglb_dotdot
    ERROR_VARIABLE err_vglb_dotdot
    TIMEOUT 10
)
if(NOT rc_vglb_dotdot STREQUAL "1" OR NOT out_vglb_dotdot STREQUAL "")
    message(FATAL_ERROR "validate-glb must reject '..' path with rc=1 (got rc=${rc_vglb_dotdot})")
endif()
assert_no_canary("${err_vglb_dotdot}" "validate-glb dotdot stderr")

# 8f. Ancestor junction/symlink fails with rc=1, empty stdout, zero canary leak.
file(COPY_FILE "${flat_glb_path}" "${junc_target}/nested_child/canary_junc.glb")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" validate-glb "${junc_dir}/nested_child/canary_junc.glb"
    RESULT_VARIABLE rc_vglb_junc
    OUTPUT_VARIABLE out_vglb_junc
    ERROR_VARIABLE err_vglb_junc
    TIMEOUT 10
)
if(NOT rc_vglb_junc STREQUAL "1" OR NOT out_vglb_junc STREQUAL "")
    message(FATAL_ERROR "validate-glb must reject ancestor junction with rc=1 (got rc=${rc_vglb_junc})")
endif()
assert_no_canary("${err_vglb_junc}" "validate-glb junction stderr")

# 8g. Extra argument returns rc=64 with empty stdout.
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" validate-glb "${flat_glb_path}" --extra
    RESULT_VARIABLE rc_vglb_usage
    OUTPUT_VARIABLE out_vglb_usage
    ERROR_VARIABLE err_vglb_usage
    TIMEOUT 10
)
if(NOT rc_vglb_usage STREQUAL "64" OR NOT out_vglb_usage STREQUAL "")
    message(FATAL_ERROR "validate-glb extra arg expected rc=64 and empty stdout (got rc=${rc_vglb_usage})")
endif()

# ---------------------------------------------------------------------------
# 9. asset-recon-iso (public only, --private-jsonl, corrupt ISO, dir-as-iso,
#    '..', ancestor junction, bad usage)
# ---------------------------------------------------------------------------
set(disc_iso "${OMEGA_TEST_WORK_ROOT}/canary_disc_secret.iso")
set(corrupt_iso "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_secret.iso")
set(private_iso_jsonl "${OMEGA_TEST_WORK_ROOT}/private_iso_records.jsonl")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${disc_iso}"
    RESULT_VARIABLE rc_iso
    OUTPUT_VARIABLE out_iso
    ERROR_VARIABLE err_iso
    TIMEOUT 15
)
normalize_text(out_iso "${out_iso}")
normalize_text(err_iso "${err_iso}")
if(NOT rc_iso STREQUAL "0")
    message(FATAL_ERROR "asset-recon-iso failed (rc=${rc_iso}): stdout=[${out_iso}] stderr=[${err_iso}]")
endif()
if(NOT err_iso STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso expected empty stderr, got: [${err_iso}]")
endif()
assert_no_canary("${out_iso}" "asset-recon-iso stdout")
assert_no_canary("${err_iso}" "asset-recon-iso stderr")

string(JSON iso_reconciled GET "${out_iso}" reconciled)
string(JSON iso_discovered GET "${out_iso}" discovered_nodes)
string(JSON iso_canonical GET "${out_iso}" outcome_counts canonical_decoded)
string(JSON iso_passive GET "${out_iso}" outcome_counts passive_described)
string(JSON iso_unknown GET "${out_iso}" outcome_counts unknown_format)
if(NOT iso_reconciled STREQUAL "ON" AND NOT iso_reconciled STREQUAL "true")
    message(FATAL_ERROR "asset-recon-iso reconciled != true: ${iso_reconciled}")
endif()
if(NOT iso_discovered STREQUAL "4" OR
   NOT iso_canonical STREQUAL "2" OR
   NOT iso_passive STREQUAL "1" OR
   NOT iso_unknown STREQUAL "1")
    message(FATAL_ERROR "asset-recon-iso count mismatch: ${out_iso}")
endif()
if(EXISTS "${private_iso_jsonl}")
    message(FATAL_ERROR "ISO private JSONL must not be created unless explicitly requested")
endif()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${disc_iso}" --private-jsonl "${private_iso_jsonl}"
    RESULT_VARIABLE rc_iso2
    OUTPUT_VARIABLE out_iso2
    ERROR_VARIABLE err_iso2
    TIMEOUT 15
)
normalize_text(out_iso2 "${out_iso2}")
normalize_text(err_iso2 "${err_iso2}")
if(NOT rc_iso2 STREQUAL "0" OR NOT out_iso2 STREQUAL out_iso OR NOT err_iso2 STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso --private-jsonl mismatch (rc=${rc_iso2}): stderr=[${err_iso2}]")
endif()
assert_no_canary("${out_iso2}" "asset-recon-iso --private-jsonl stdout")
if(NOT EXISTS "${private_iso_jsonl}")
    message(FATAL_ERROR "ISO private JSONL file was not created")
endif()
file(STRINGS "${private_iso_jsonl}" iso_private_lines)
list(LENGTH iso_private_lines iso_private_line_count)
if(NOT iso_private_line_count EQUAL 4)
    message(FATAL_ERROR "expected 4 ISO private JSONL lines, got ${iso_private_line_count}")
endif()
foreach(line IN LISTS iso_private_lines)
    string(JSON is_priv GET "${line}" owner_private_non_public)
    if(NOT is_priv STREQUAL "ON" AND NOT is_priv STREQUAL "true")
        message(FATAL_ERROR "ISO private JSONL line missing owner_private_non_public=true: ${line}")
    endif()
endforeach()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${corrupt_iso}"
    RESULT_VARIABLE rc_iso_bad
    OUTPUT_VARIABLE out_iso_bad
    ERROR_VARIABLE err_iso_bad
    TIMEOUT 10
)
if(NOT rc_iso_bad STREQUAL "1" OR NOT out_iso_bad STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso corrupt ISO expected rc=1 and empty stdout (got rc=${rc_iso_bad})")
endif()
assert_no_canary("${err_iso_bad}" "asset-recon-iso corrupt ISO stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${recon_root}"
    RESULT_VARIABLE rc_iso_dir
    OUTPUT_VARIABLE out_iso_dir
    ERROR_VARIABLE err_iso_dir
    TIMEOUT 10
)
if(NOT rc_iso_dir STREQUAL "1" OR NOT out_iso_dir STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso directory expected rc=1 and empty stdout (got rc=${rc_iso_dir})")
endif()
assert_no_canary("${err_iso_dir}" "asset-recon-iso directory stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_disc_secret.iso"
    RESULT_VARIABLE rc_iso_dotdot
    OUTPUT_VARIABLE out_iso_dotdot
    ERROR_VARIABLE err_iso_dotdot
    TIMEOUT 10
)
if(NOT rc_iso_dotdot STREQUAL "1" OR NOT out_iso_dotdot STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso '..' path expected rc=1 and empty stdout (got rc=${rc_iso_dotdot})")
endif()
assert_no_canary("${err_iso_dotdot}" "asset-recon-iso '..' stderr")

file(COPY_FILE "${disc_iso}" "${junc_target}/nested_child/canary_junc.iso")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${junc_dir}/nested_child/canary_junc.iso"
    RESULT_VARIABLE rc_iso_junc
    OUTPUT_VARIABLE out_iso_junc
    ERROR_VARIABLE err_iso_junc
    TIMEOUT 10
)
if(NOT rc_iso_junc STREQUAL "1" OR NOT out_iso_junc STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso junction ancestor expected rc=1 and empty stdout (got rc=${rc_iso_junc})")
endif()
assert_no_canary("${err_iso_junc}" "asset-recon-iso junction stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${disc_iso}" --bogus "${private_iso_jsonl}"
    RESULT_VARIABLE rc_iso_flag
    OUTPUT_VARIABLE out_iso_flag
    ERROR_VARIABLE err_iso_flag
    TIMEOUT 10
)
if(NOT rc_iso_flag STREQUAL "64" OR NOT out_iso_flag STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso bad flag expected rc=64 and empty stdout (got rc=${rc_iso_flag})")
endif()

# Same-file collision on --private-jsonl must fail with rc=64, empty stdout, and leave ISO untouched.
file(SHA256 "${disc_iso}" disc_iso_sha_before)
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${disc_iso}" --private-jsonl "${disc_iso}"
    RESULT_VARIABLE rc_iso_same
    OUTPUT_VARIABLE out_iso_same
    ERROR_VARIABLE err_iso_same
    TIMEOUT 10
)
if(NOT rc_iso_same STREQUAL "64" OR NOT out_iso_same STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso same-file --private-jsonl collision expected rc=64 and empty stdout (got rc=${rc_iso_same})")
endif()
assert_no_canary("${err_iso_same}" "asset-recon-iso same-file collision stderr")
file(SHA256 "${disc_iso}" disc_iso_sha_after)
if(NOT disc_iso_sha_after STREQUAL "${disc_iso_sha_before}")
    message(FATAL_ERROR "asset-recon-iso same-file --private-jsonl collision modified input ISO!")
endif()

if(WIN32)
    set(disc_iso_upper "${OMEGA_TEST_WORK_ROOT}/CANARY_DISC_SECRET.ISO")
    execute_process(
        COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${disc_iso}" --private-jsonl "${disc_iso_upper}"
        RESULT_VARIABLE rc_iso_same_case
        OUTPUT_VARIABLE out_iso_same_case
        ERROR_VARIABLE err_iso_same_case
        TIMEOUT 10
    )
    if(NOT rc_iso_same_case STREQUAL "64" OR NOT out_iso_same_case STREQUAL "")
        message(FATAL_ERROR "asset-recon-iso Windows case-folded --private-jsonl collision expected rc=64 (got rc=${rc_iso_same_case})")
    endif()
    assert_no_canary("${err_iso_same_case}" "asset-recon-iso case-folded collision stderr")
    file(SHA256 "${disc_iso}" disc_iso_sha_after_case)
    if(NOT disc_iso_sha_after_case STREQUAL "${disc_iso_sha_before}")
        message(FATAL_ERROR "asset-recon-iso case-folded --private-jsonl collision modified input ISO!")
    endif()
endif()

# --private-jsonl negative checks: '..' traversal (rc=1), empty path "" (rc=64), junction ancestor (rc=1), empty <iso> "" (rc=64).
set(iso_priv_dotdot_target "${OMEGA_TEST_WORK_ROOT}/canary_priv_dotdot.jsonl")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${disc_iso}" --private-jsonl "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_priv_dotdot.jsonl"
    RESULT_VARIABLE rc_iso_priv_dotdot
    OUTPUT_VARIABLE out_iso_priv_dotdot
    ERROR_VARIABLE err_iso_priv_dotdot
    TIMEOUT 10
)
if(NOT rc_iso_priv_dotdot STREQUAL "1" OR NOT out_iso_priv_dotdot STREQUAL "" OR EXISTS "${iso_priv_dotdot_target}")
    message(FATAL_ERROR "asset-recon-iso --private-jsonl '..' expected rc=1, empty stdout, and no file created (got rc=${rc_iso_priv_dotdot})")
endif()
assert_no_canary("${err_iso_priv_dotdot}" "asset-recon-iso --private-jsonl '..' stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${disc_iso}" --private-jsonl ""
    RESULT_VARIABLE rc_iso_priv_empty
    OUTPUT_VARIABLE out_iso_priv_empty
    ERROR_VARIABLE err_iso_priv_empty
    TIMEOUT 10
)
if(NOT rc_iso_priv_empty STREQUAL "64" OR NOT out_iso_priv_empty STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso --private-jsonl '' expected rc=64 and empty stdout (got rc=${rc_iso_priv_empty})")
endif()
assert_no_canary("${err_iso_priv_empty}" "asset-recon-iso --private-jsonl empty stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso "${disc_iso}" --private-jsonl "${junc_dir}/nested_child/canary_junc_priv.jsonl"
    RESULT_VARIABLE rc_iso_priv_junc
    OUTPUT_VARIABLE out_iso_priv_junc
    ERROR_VARIABLE err_iso_priv_junc
    TIMEOUT 10
)
if(NOT rc_iso_priv_junc STREQUAL "1" OR NOT out_iso_priv_junc STREQUAL "" OR EXISTS "${junc_target}/nested_child/canary_junc_priv.jsonl")
    message(FATAL_ERROR "asset-recon-iso --private-jsonl junction ancestor expected rc=1 and no file created (got rc=${rc_iso_priv_junc})")
endif()
assert_no_canary("${err_iso_priv_junc}" "asset-recon-iso --private-jsonl junction stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" asset-recon-iso ""
    RESULT_VARIABLE rc_iso_empty
    OUTPUT_VARIABLE out_iso_empty
    ERROR_VARIABLE err_iso_empty
    TIMEOUT 10
)
if(NOT rc_iso_empty STREQUAL "64" OR NOT out_iso_empty STREQUAL "")
    message(FATAL_ERROR "asset-recon-iso empty <iso> expected rc=64 and empty stdout (got rc=${rc_iso_empty})")
endif()
assert_no_canary("${err_iso_empty}" "asset-recon-iso empty iso stderr")

# ---------------------------------------------------------------------------
# 10. iso-list-levels (valid NTSC-U disc ISO, corrupt ISO, directory,
#     '..', ancestor junction, bad usage)
# ---------------------------------------------------------------------------
set(game_disc_iso "${OMEGA_TEST_WORK_ROOT}/canary_game_disc_secret.iso")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" iso-list-levels "${game_disc_iso}"
    RESULT_VARIABLE rc_ill
    OUTPUT_VARIABLE out_ill
    ERROR_VARIABLE err_ill
    TIMEOUT 15
)
normalize_text(out_ill "${out_ill}")
normalize_text(err_ill "${err_ill}")
if(NOT rc_ill STREQUAL "0" OR NOT err_ill STREQUAL "")
    message(FATAL_ERROR "iso-list-levels failed (rc=${rc_ill}): stdout=[${out_ill}] stderr=[${err_ill}]")
endif()
assert_no_canary("${out_ill}" "iso-list-levels stdout")
assert_no_canary("${err_ill}" "iso-list-levels stderr")

string(JSON ill_ver GET "${out_ill}" schema_version)
string(JSON ill_cmd GET "${out_ill}" command)
string(JSON ill_build GET "${out_ill}" build)
string(JSON ill_avail GET "${out_ill}" available_level_count)
string(JSON ill_complete GET "${out_ill}" complete_level_count)
string(JSON ill_known_cnt GET "${out_ill}" known_retail_level_count)
string(JSON ill_known_len LENGTH "${out_ill}" known_retail_levels)
string(JSON ill_known_0 GET "${out_ill}" known_retail_levels 0)
string(JSON ill_mov_present GET "${out_ill}" opening_movie_archive_present)
string(JSON ill_mov_cnt GET "${out_ill}" opening_movie_member_count)
if(NOT ill_ver STREQUAL "1" OR
   NOT ill_cmd STREQUAL "iso-list-levels" OR
   NOT ill_build STREQUAL "NTSC-U SCUS-97264" OR
   NOT ill_avail STREQUAL "3" OR
   NOT ill_complete STREQUAL "2" OR
   NOT ill_known_cnt STREQUAL "1" OR
   NOT ill_known_len STREQUAL "1" OR
   NOT ill_known_0 STREQUAL "MINSK" OR
   (NOT ill_mov_present STREQUAL "ON" AND NOT ill_mov_present STREQUAL "true") OR
   NOT ill_mov_cnt STREQUAL "1")
    message(FATAL_ERROR "iso-list-levels JSON mismatch: ${out_ill}")
endif()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" iso-list-levels "${corrupt_iso}"
    RESULT_VARIABLE rc_ill_bad
    OUTPUT_VARIABLE out_ill_bad
    ERROR_VARIABLE err_ill_bad
    TIMEOUT 10
)
if(NOT rc_ill_bad STREQUAL "2" OR NOT out_ill_bad STREQUAL "")
    message(FATAL_ERROR "iso-list-levels corrupt ISO expected rc=2 and empty stdout (got rc=${rc_ill_bad})")
endif()
assert_no_canary("${err_ill_bad}" "iso-list-levels corrupt ISO stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" iso-list-levels "${recon_root}"
    RESULT_VARIABLE rc_ill_dir
    OUTPUT_VARIABLE out_ill_dir
    ERROR_VARIABLE err_ill_dir
    TIMEOUT 10
)
if(NOT rc_ill_dir STREQUAL "1" OR NOT out_ill_dir STREQUAL "")
    message(FATAL_ERROR "iso-list-levels directory expected rc=1 and empty stdout (got rc=${rc_ill_dir})")
endif()
assert_no_canary("${err_ill_dir}" "iso-list-levels directory stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" iso-list-levels "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_game_disc_secret.iso"
    RESULT_VARIABLE rc_ill_dotdot
    OUTPUT_VARIABLE out_ill_dotdot
    ERROR_VARIABLE err_ill_dotdot
    TIMEOUT 10
)
if(NOT rc_ill_dotdot STREQUAL "1" OR NOT out_ill_dotdot STREQUAL "")
    message(FATAL_ERROR "iso-list-levels '..' path expected rc=1 and empty stdout (got rc=${rc_ill_dotdot})")
endif()
assert_no_canary("${err_ill_dotdot}" "iso-list-levels '..' stderr")

file(COPY_FILE "${game_disc_iso}" "${junc_target}/nested_child/canary_game_junc.iso")
execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" iso-list-levels "${junc_dir}/nested_child/canary_game_junc.iso"
    RESULT_VARIABLE rc_ill_junc
    OUTPUT_VARIABLE out_ill_junc
    ERROR_VARIABLE err_ill_junc
    TIMEOUT 10
)
if(NOT rc_ill_junc STREQUAL "1" OR NOT out_ill_junc STREQUAL "")
    message(FATAL_ERROR "iso-list-levels junction ancestor expected rc=1 and empty stdout (got rc=${rc_ill_junc})")
endif()
assert_no_canary("${err_ill_junc}" "iso-list-levels junction stderr")

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" iso-list-levels "${game_disc_iso}" --extra
    RESULT_VARIABLE rc_ill_usage
    OUTPUT_VARIABLE out_ill_usage
    ERROR_VARIABLE err_ill_usage
    TIMEOUT 10
)
if(NOT rc_ill_usage STREQUAL "64" OR NOT out_ill_usage STREQUAL "")
    message(FATAL_ERROR "iso-list-levels extra arg expected rc=64 and empty stdout (got rc=${rc_ill_usage})")
endif()

execute_process(
    COMMAND "${OMEGA_TOOL_EXECUTABLE}" iso-list-levels ""
    RESULT_VARIABLE rc_ill_empty
    OUTPUT_VARIABLE out_ill_empty
    ERROR_VARIABLE err_ill_empty
    TIMEOUT 10
)
if(NOT rc_ill_empty STREQUAL "64" OR NOT out_ill_empty STREQUAL "")
    message(FATAL_ERROR "iso-list-levels empty <iso> expected rc=64 and empty stdout (got rc=${rc_ill_empty})")
endif()
assert_no_canary("${err_ill_empty}" "iso-list-levels empty iso stderr")

# Read-only level-model inventory: identical aggregates for extracted and ISO sources.
set(model_expected "{\"schema_version\":1,\"skm\":0,\"ska\":0,\"skas\":0,\"skl\":1,\"candidates\":2,\"failed\":1,\"archives\":1,\"archive_failures\":0,\"archive_skipped\":0,\"truncated\":false}\n")
foreach(model_source IN ITEMS "canary_models_root" "canary_models.iso")
    execute_process(
        COMMAND "${OMEGA_TOOL_EXECUTABLE}" level-model-inventory "${OMEGA_TEST_WORK_ROOT}/${model_source}" canary123
        RESULT_VARIABLE model_rc OUTPUT_VARIABLE model_out ERROR_VARIABLE model_err TIMEOUT 15)
    normalize_text(model_out "${model_out}")
    if(NOT model_rc STREQUAL "0" OR NOT model_out STREQUAL model_expected OR NOT model_err STREQUAL "")
        message(FATAL_ERROR "level-model-inventory aggregate mismatch (rc=${model_rc}): ${model_out} ${model_err}")
    endif()
    assert_no_canary("${model_out}${model_err}" "level-model-inventory success")
endforeach()

function(check_model_rejection expected_rc)
    execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" level-model-inventory ${ARGN}
        RESULT_VARIABLE model_rc OUTPUT_VARIABLE model_out ERROR_VARIABLE model_err TIMEOUT 10)
    if(NOT model_rc STREQUAL "${expected_rc}" OR NOT model_out STREQUAL "")
        message(FATAL_ERROR "level-model-inventory rejection mismatch: rc=${model_rc}, expected=${expected_rc}, stdout=${model_out}")
    endif()
    assert_no_canary("${model_err}" "level-model-inventory rejection")
endfunction()
check_model_rejection(64)
check_model_rejection(64 "${OMEGA_TEST_WORK_ROOT}/canary_models.iso")
check_model_rejection(64 "${OMEGA_TEST_WORK_ROOT}/canary_models.iso" CANARY123 --extra)
check_model_rejection(64 "${OMEGA_TEST_WORK_ROOT}/canary_models.iso" ../CANARY123)
check_model_rejection(64 "${OMEGA_TEST_WORK_ROOT}/canary_models.iso" CANARY12345678901234567890123456789)
check_model_rejection(1 "${OMEGA_TEST_WORK_ROOT}/canary_missing.iso" CANARY123)
check_model_rejection(2 "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_secret.iso" CANARY123)
check_model_rejection(2 "${OMEGA_TEST_WORK_ROOT}/canary_models.iso" CANARY404)

# COMMON is a fixed shared scope, distinct from level selection.
set(common_expected "{\"schema_version\":1,\"skm\":0,\"ska\":1,\"skas\":0,\"skl\":0,\"candidates\":1,\"failed\":0,\"archives\":1,\"archive_failures\":0,\"archive_skipped\":0,\"truncated\":false}\n")
set(common_zero_expected "{\"schema_version\":1,\"skm\":0,\"ska\":0,\"skas\":0,\"skl\":0,\"candidates\":0,\"failed\":0,\"archives\":0,\"archive_failures\":0,\"archive_skipped\":0,\"truncated\":false}\n")
foreach(common_case IN ITEMS common common_zero)
    foreach(common_form IN ITEMS root iso)
        if(common_form STREQUAL "root")
            set(common_source "${OMEGA_TEST_WORK_ROOT}/canary_${common_case}_root")
        else()
            set(common_source "${OMEGA_TEST_WORK_ROOT}/canary_${common_case}.iso")
        endif()
        execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" common-model-inventory "${common_source}"
            RESULT_VARIABLE common_rc OUTPUT_VARIABLE common_out ERROR_VARIABLE common_err TIMEOUT 15)
        normalize_text(common_out "${common_out}")
        set(common_expected_name "${common_case}_expected")
        if(NOT common_rc STREQUAL "0" OR NOT common_out STREQUAL "${${common_expected_name}}" OR NOT common_err STREQUAL "")
            message(FATAL_ERROR "common-model-inventory aggregate mismatch (rc=${common_rc}): ${common_out} ${common_err}")
        endif()
        assert_no_canary("${common_out}${common_err}" "common-model-inventory success")
    endforeach()
endforeach()

function(check_common_rejection expected_rc)
    execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" common-model-inventory ${ARGN}
        RESULT_VARIABLE common_rc OUTPUT_VARIABLE common_out ERROR_VARIABLE common_err TIMEOUT 10)
    if(NOT common_rc STREQUAL "${expected_rc}" OR NOT common_out STREQUAL "")
        message(FATAL_ERROR "common-model-inventory rejection mismatch: rc=${common_rc}, expected=${expected_rc}, stdout=${common_out}")
    endif()
    assert_no_canary("${common_err}" "common-model-inventory rejection")
endfunction()
check_common_rejection(64)
check_common_rejection(64 "${OMEGA_TEST_WORK_ROOT}/canary_common.iso" CANARY123)
check_common_rejection(64 "${OMEGA_TEST_WORK_ROOT}/canary_common.iso" --prefix GAMEDATA)
check_common_rejection(1 "${OMEGA_TEST_WORK_ROOT}/canary_missing.iso")
check_common_rejection(2 "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_secret.iso")
foreach(common_absent IN ITEMS "canary_models.iso" "canary_models_root")
    execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" common-model-inventory "${OMEGA_TEST_WORK_ROOT}/${common_absent}"
        RESULT_VARIABLE common_rc OUTPUT_VARIABLE common_out ERROR_VARIABLE common_err TIMEOUT 10)
    if(NOT common_rc STREQUAL "2" OR NOT common_out STREQUAL "" OR NOT common_err MATCHES "missing-required-file")
        message(FATAL_ERROR "absent COMMON scope must be reported unavailable")
    endif()
    assert_no_canary("${common_err}" "common-model-inventory unavailable")
endforeach()
execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" canary_unknown_inventory "${OMEGA_TEST_WORK_ROOT}/canary_common.iso"
    RESULT_VARIABLE unknown_rc OUTPUT_VARIABLE unknown_out ERROR_VARIABLE unknown_err TIMEOUT 10)
if(NOT unknown_rc STREQUAL "64" OR NOT unknown_out STREQUAL "")
    message(FATAL_ERROR "unknown inventory command must reject with usage")
endif()
assert_no_canary("${unknown_err}" "unknown inventory command")

# Mounted model-name coverage has a closed anonymous JSON/error contract.
# The existing CTest process-contract registration runs all cases below.
function(assert_name_coverage expected_rc expected_out expected_err)
    normalize_text(coverage_out "${coverage_out}")
    normalize_text(coverage_err "${coverage_err}")
    assert_no_canary("${coverage_out}${coverage_err}" "model-name-coverage streams")
    if(NOT coverage_rc STREQUAL "${expected_rc}" OR
       NOT coverage_out STREQUAL "${expected_out}" OR
       NOT coverage_err STREQUAL "${expected_err}")
        message(FATAL_ERROR "model-name-coverage closed output contract mismatch (rc=${coverage_rc}, expected=${expected_rc})")
    endif()
endfunction()

function(check_name_coverage expected_rc expected_out expected_err)
    execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" model-name-coverage ${ARGN}
        RESULT_VARIABLE coverage_rc OUTPUT_VARIABLE coverage_out ERROR_VARIABLE coverage_err TIMEOUT 10)
    assert_name_coverage("${expected_rc}" "${expected_out}" "${expected_err}")
endfunction()

# 32 distinct contributing members permit disclosure; zero categories are valid.
# Seven unmatched occurrences per list give 224, including repeated occurrences
# across members. Exact equality also forbids extra fields or additional lines.
check_name_coverage(0 "{\"schema_version\":1,\"status\":\"complete\",\"queries\":224,\"unique\":0,\"ambiguous\":0,\"unmatched\":224}\n" ""
    "${OMEGA_TEST_WORK_ROOT}/canary_coverage_complete_root")
foreach(coverage_form IN ITEMS "_root" ".iso")
    check_name_coverage(0 "{\"schema_version\":1,\"status\":\"complete\",\"queries\":224,\"unique\":32,\"ambiguous\":32,\"unmatched\":160}\n" ""
        "${OMEGA_TEST_WORK_ROOT}/canary_coverage_matched${coverage_form}")
endforeach()
check_name_coverage(0 "{\"schema_version\":1,\"status\":\"suppressed\"}\n" ""
    "${OMEGA_TEST_WORK_ROOT}/canary_coverage_cohort31.iso")
foreach(coverage_case IN ITEMS cohort31 single empty)
    # A single list's 59 eligible records cannot satisfy a 32-member cohort.
    check_name_coverage(0 "{\"schema_version\":1,\"status\":\"suppressed\"}\n" ""
        "${OMEGA_TEST_WORK_ROOT}/canary_coverage_${coverage_case}_root")
endforeach()

check_name_coverage(64 "" "model-name-coverage [invalid_args]\n")
check_name_coverage(64 "" "model-name-coverage [invalid_args]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_coverage_complete_root" CANARY_MODEL_SECRET)
# Preserve the explicit empty argument: unquoted ARGN expansion would drop it.
execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" model-name-coverage ""
    RESULT_VARIABLE coverage_rc OUTPUT_VARIABLE coverage_out ERROR_VARIABLE coverage_err TIMEOUT 10)
assert_name_coverage(64 "" "model-name-coverage [invalid_args]\n")
check_name_coverage(1 "" "model-name-coverage [unsafe_root]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_coverage_complete_root")
check_name_coverage(1 "" "model-name-coverage [unsafe_root]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_missing_coverage_root")
check_name_coverage(2 "" "model-name-coverage [mount_failed]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_secret.iso")
foreach(coverage_case IN ITEMS missing_common missing_level)
    check_name_coverage(2 "" "model-name-coverage [missing_scope]\n"
        "${OMEGA_TEST_WORK_ROOT}/canary_coverage_${coverage_case}_root")
endforeach()
check_name_coverage(2 "" "model-name-coverage [incomplete]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_coverage_malformed_root")
check_name_coverage(2 "" "model-name-coverage [limit_exceeded]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_coverage_limited_root")

# Mounted stream coverage is opt-in and has its own closed anonymous contract.
# Registered by the existing omega_tool_asset_recon_process_contract CTest.
function(assert_stream_coverage expected_rc expected_out expected_err)
    normalize_text(stream_out "${stream_out}")
    normalize_text(stream_err "${stream_err}")
    assert_no_canary("${stream_out}${stream_err}" "model-stream-coverage streams")
    if(NOT stream_rc STREQUAL "${expected_rc}" OR
       NOT stream_out STREQUAL "${expected_out}" OR
       NOT stream_err STREQUAL "${expected_err}")
        message(FATAL_ERROR "model-stream-coverage closed output contract mismatch (rc=${stream_rc}, expected=${expected_rc}; stdout=[${stream_out}]; stderr=[${stream_err}])")
    endif()
endfunction()

function(check_stream_coverage expected_rc expected_out expected_err)
    execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" model-stream-coverage ${ARGN}
        RESULT_VARIABLE stream_rc OUTPUT_VARIABLE stream_out ERROR_VARIABLE stream_err TIMEOUT 10)
    assert_stream_coverage("${expected_rc}" "${expected_out}" "${expected_err}")
endfunction()

# Hash paths and contents throughout this synthetic work root before/after the
# command group. This catches source mutations and report files even on failure.
set(stream_snapshot_code [=[
import hashlib, pathlib, sys
root = pathlib.Path(sys.argv[1])
digest = hashlib.sha256()
for path in sorted(root.rglob('*')):
    if path.is_file():
        digest.update(path.relative_to(root).as_posix().encode('utf-8') + b'\0')
        with path.open('rb') as source:
            for block in iter(lambda: source.read(65536), b''):
                digest.update(block)
print(digest.hexdigest())
]=])
execute_process(COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B -c "${stream_snapshot_code}" "${OMEGA_TEST_WORK_ROOT}"
    RESULT_VARIABLE stream_snapshot_rc OUTPUT_VARIABLE stream_snapshot_before ERROR_VARIABLE stream_snapshot_err TIMEOUT 15)
if(NOT stream_snapshot_rc STREQUAL "0" OR NOT stream_snapshot_err STREQUAL "")
    message(FATAL_ERROR "stream coverage initial read-only snapshot failed")
endif()

set(stream_complete "{\"schema_version\":1,\"status\":\"complete\",\"members\":32,\"chunks\":128,\"direct\":64,\"after_word\":32,\"after_block\":32,\"count_agreement\":32}\n")
set(stream_nonmatch "{\"schema_version\":1,\"status\":\"complete\",\"members\":32,\"chunks\":32,\"direct\":0,\"after_word\":0,\"after_block\":0,\"count_agreement\":0}\n")
set(stream_suppressed "{\"schema_version\":1,\"status\":\"suppressed\"}\n")
foreach(stream_form IN ITEMS "_root" ".iso")
    check_stream_coverage(0 "${stream_complete}" ""
        "${OMEGA_TEST_WORK_ROOT}/canary_stream_complete${stream_form}")
    # A valid descriptor with nonmatching command walks is an observation.
    check_stream_coverage(0 "${stream_nonmatch}" ""
        "${OMEGA_TEST_WORK_ROOT}/canary_stream_nonmatch${stream_form}")
    # 61 identical positive chunks still contribute only one member occurrence.
    check_stream_coverage(0 "${stream_suppressed}" ""
        "${OMEGA_TEST_WORK_ROOT}/canary_stream_single${stream_form}")
    check_stream_coverage(2 "" "model-stream-coverage [incomplete]\n"
        "${OMEGA_TEST_WORK_ROOT}/canary_stream_malformed${stream_form}")
endforeach()
check_stream_coverage(0 "${stream_suppressed}" ""
    "${OMEGA_TEST_WORK_ROOT}/canary_coverage_empty_root")

check_stream_coverage(64 "" "model-stream-coverage [invalid_args]\n")
foreach(stream_extra IN ITEMS CANARY_MODEL_SECRET --json --private-jsonl --scope --member --filter)
    check_stream_coverage(64 "" "model-stream-coverage [invalid_args]\n"
        "${OMEGA_TEST_WORK_ROOT}/canary_stream_complete_root" "${stream_extra}")
endforeach()
# Preserve the explicit empty source rather than losing it in ARGN expansion.
execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" model-stream-coverage ""
    RESULT_VARIABLE stream_rc OUTPUT_VARIABLE stream_out ERROR_VARIABLE stream_err TIMEOUT 10)
assert_stream_coverage(64 "" "model-stream-coverage [invalid_args]\n")
check_stream_coverage(1 "" "model-stream-coverage [unsafe_root]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_stream_complete_root")
check_stream_coverage(1 "" "model-stream-coverage [unsafe_root]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_missing_stream_root")
check_stream_coverage(1 "" "model-stream-coverage [unsafe_root]\n"
    "${junc_dir}/nested_child/canary_game_junc.iso")
check_stream_coverage(2 "" "model-stream-coverage [mount_failed]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_secret.iso")
foreach(stream_missing IN ITEMS missing_common missing_level)
    check_stream_coverage(2 "" "model-stream-coverage [missing_scope]\n"
        "${OMEGA_TEST_WORK_ROOT}/canary_coverage_${stream_missing}_root")
endforeach()
check_stream_coverage(2 "" "model-stream-coverage [limit_exceeded]\n"
    "${OMEGA_TEST_WORK_ROOT}/canary_coverage_limited_root")
# unavailable requires contained allocation/exception fault injection and cannot
# be forced deterministically by a source fixture in this process contract.

# Running an existing inventory over the same full source must retain its exact
# prior output. Merely mounting models does not opt into stream coverage.
execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" common-model-inventory
        "${OMEGA_TEST_WORK_ROOT}/canary_stream_complete_root"
    RESULT_VARIABLE stream_rc OUTPUT_VARIABLE stream_out ERROR_VARIABLE stream_err TIMEOUT 10)
assert_stream_coverage(0 "${common_zero_expected}" "")

execute_process(COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B -c "${stream_snapshot_code}" "${OMEGA_TEST_WORK_ROOT}"
    RESULT_VARIABLE stream_snapshot_rc OUTPUT_VARIABLE stream_snapshot_after ERROR_VARIABLE stream_snapshot_err TIMEOUT 15)
if(NOT stream_snapshot_rc STREQUAL "0" OR NOT stream_snapshot_err STREQUAL "" OR
   NOT stream_snapshot_after STREQUAL stream_snapshot_before)
    message(FATAL_ERROR "model-stream-coverage modified synthetic files or wrote an unsolicited report")
endif()

# Model-Array-Coverage.md: exact anonymous output through the same registered
# omega_tool_asset_recon_process_contract CTest, for generated folders and ISO.
function(assert_array_coverage expected_rc expected_out expected_err)
    normalize_text(array_out "${array_out}")
    normalize_text(array_err "${array_err}")
    assert_no_canary("${array_out}${array_err}" "model-array-coverage streams")
    if(NOT array_rc STREQUAL "${expected_rc}" OR
       NOT array_out STREQUAL "${expected_out}" OR
       NOT array_err STREQUAL "${expected_err}")
        message(FATAL_ERROR "model-array-coverage closed output contract mismatch (rc=${array_rc}, expected=${expected_rc}; stdout=[${array_out}]; stderr=[${array_err}])")
    endif()
endfunction()

function(check_array_coverage expected_rc expected_out expected_err)
    execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" model-array-coverage ${ARGN}
        RESULT_VARIABLE array_rc OUTPUT_VARIABLE array_out ERROR_VARIABLE array_err TIMEOUT 10)
    assert_array_coverage("${expected_rc}" "${expected_out}" "${expected_err}")
endfunction()

execute_process(COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B -c "${stream_snapshot_code}" "${OMEGA_TEST_WORK_ROOT}"
    RESULT_VARIABLE array_snapshot_rc OUTPUT_VARIABLE array_snapshot_before ERROR_VARIABLE array_snapshot_err TIMEOUT 15)
if(NOT array_snapshot_rc STREQUAL "0" OR NOT array_snapshot_err STREQUAL "")
    message(FATAL_ERROR "array coverage initial read-only snapshot failed")
endif()

set(array_complete "{\"schema_version\":1,\"status\":\"complete\",\"members\":32,\"chunks\":64,\"paired\":32,\"plus_two\":32,\"level_pair\":32,\"level_plus_two\":32,\"nondegenerate\":32}\n")
set(array_nonmatch "{\"schema_version\":1,\"status\":\"complete\",\"members\":32,\"chunks\":32,\"paired\":0,\"plus_two\":0,\"level_pair\":0,\"level_plus_two\":0,\"nondegenerate\":0}\n")
set(array_suppressed "{\"schema_version\":1,\"status\":\"suppressed\"}\n")
foreach(array_form IN ITEMS "_root" ".iso")
    check_array_coverage(0 "${array_complete}" ""
        "${OMEGA_TEST_WORK_ROOT}/canary_array_complete${array_form}")
    check_array_coverage(0 "${array_nonmatch}" ""
        "${OMEGA_TEST_WORK_ROOT}/canary_stream_nonmatch${array_form}")
    foreach(array_case IN ITEMS cohort31 single small_outcome empty)
        check_array_coverage(0 "${array_suppressed}" ""
            "${OMEGA_TEST_WORK_ROOT}/canary_array_${array_case}${array_form}")
    endforeach()
    # Repeat typed failures: no partial aggregates or unstable diagnostics.
    foreach(array_repeat RANGE 1 2)
        foreach(array_missing IN ITEMS missing_common missing_level)
            check_array_coverage(2 "" "model-array-coverage [missing_scope]\n"
                "${OMEGA_TEST_WORK_ROOT}/canary_array_${array_missing}${array_form}")
        endforeach()
        check_array_coverage(2 "" "model-array-coverage [incomplete]\n"
            "${OMEGA_TEST_WORK_ROOT}/canary_array_malformed${array_form}")
        check_array_coverage(2 "" "model-array-coverage [limit_exceeded]\n"
            "${OMEGA_TEST_WORK_ROOT}/canary_array_limited${array_form}")
    endforeach()
endforeach()

check_array_coverage(64 "" "model-array-coverage [invalid_args]\n")
foreach(array_extra IN ITEMS CANARY_MODEL_SECRET --json --private-jsonl --scope --member --filter)
    check_array_coverage(64 "" "model-array-coverage [invalid_args]\n"
        "${OMEGA_TEST_WORK_ROOT}/canary_array_complete_root" "${array_extra}")
endforeach()
# Empty arguments must survive rather than being dropped by ARGN expansion.
execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" model-array-coverage ""
    RESULT_VARIABLE array_rc OUTPUT_VARIABLE array_out ERROR_VARIABLE array_err TIMEOUT 10)
assert_array_coverage(64 "" "model-array-coverage [invalid_args]\n")
foreach(array_repeat RANGE 1 2)
    check_array_coverage(1 "" "model-array-coverage [unsafe_root]\n"
        "${OMEGA_TEST_WORK_ROOT}/canary_ooscene_glb_out/../canary_array_complete_root")
    check_array_coverage(1 "" "model-array-coverage [unsafe_root]\n"
        "${OMEGA_TEST_WORK_ROOT}/canary_missing_array_root")
    check_array_coverage(1 "" "model-array-coverage [unsafe_root]\n"
        "${junc_dir}/nested_child/canary_game_junc.iso")
    check_array_coverage(2 "" "model-array-coverage [mount_failed]\n"
        "${OMEGA_TEST_WORK_ROOT}/canary_corrupt_secret.iso")
endforeach()
# unavailable requires allocation/exception injection and cannot be forced by
# a deterministic source fixture. The core suite covers finer geometry rules.

execute_process(COMMAND "${OMEGA_TOOL_EXECUTABLE}" common-model-inventory
        "${OMEGA_TEST_WORK_ROOT}/canary_array_complete_root"
    RESULT_VARIABLE array_rc OUTPUT_VARIABLE array_out ERROR_VARIABLE array_err TIMEOUT 10)
assert_array_coverage(0 "${common_zero_expected}" "")

execute_process(COMMAND "${OMEGA_PYTHON_EXECUTABLE}" -B -c "${stream_snapshot_code}" "${OMEGA_TEST_WORK_ROOT}"
    RESULT_VARIABLE array_snapshot_rc OUTPUT_VARIABLE array_snapshot_after ERROR_VARIABLE array_snapshot_err TIMEOUT 15)
if(NOT array_snapshot_rc STREQUAL "0" OR NOT array_snapshot_err STREQUAL "" OR
   NOT array_snapshot_after STREQUAL array_snapshot_before)
    message(FATAL_ERROR "model-array-coverage modified synthetic files or wrote an unsolicited report")
endif()

file(REMOVE_RECURSE "${OMEGA_TEST_WORK_ROOT}")
