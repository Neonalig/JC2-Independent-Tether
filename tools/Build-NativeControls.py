"""Build the native tether controls from the local JC2 frontend bundle."""

import argparse
from contextlib import contextmanager
from dataclasses import dataclass
from functools import partial
import hashlib
import os
from pathlib import Path
import struct
import zlib


FRONTEND_BUNDLE_HASH = 0x3128A725
FRONTEND_LOOSE_HASH = 0x615A19FA
FRONTEND_COMPRESSED_HASH = 0x16B032E9
KEYBOARD_MAP_HASH = 0xD88B3CDA
KEYBOARD_MAP_SHA256 = "3d002d450182c345ee5e2be4bdcb0abe943449e1b8dbf17fb23212e9cd35a0a4"
FRONTEND_BUNDLE_SHA256 = "27ed9542be9c6365f9872b693a6b1bac148ae379cdb02899a24d71d71c86ae1f"
FRONTEND_SHA256 = "475e57d0bce9477c5057b5891856515a438e4a3ed6617a51fb0b531dba3bc7b0"
FRONTEND_SCRIPT = 0x4B135
ROW_START = 3871
ROW_INDEX = 6
TETHER_CONTROLS = (
    (b"Release Tether", b"DETACH_GRAPPLE", b"V", 0x5A99F29E),
    (b"Retract Tether", b"DEC_GRAPPLE_DISTANCE", b"B", 0x5A99F29F),
)
LUA_HEADER = bytes.fromhex("1b 4c 75 61 50 01 04 04 04 06 08 09 09 04 3b af ef 4b")

LOADK, GETTABLE, SETTABLE = 1, 6, 9
RELATIVE_BRANCHES = {20, 28, 30}  # JMP, FORLOOP, TFORPREP in Lua 5.0
BX_MASK = 0x3FFFF
JUMP_BIAS = BX_MASK // 2
RK_CONSTANT = 250
BACKUP_NAME = "JC2IndependentTether.frontend.bak"
PROBE_BACKUP_NAME = "JC2IndependentTether.controls-probe.bak"
LIVE_BACKUP_NAME = "JC2IndependentTether.pc4-frontend.bak"
LIVE_PROBE_BACKUP_NAME = "JC2IndependentTether.pc4-probe.bak"
BACKUP_FORMAT = struct.Struct("<8sIIII32s")
BACKUP_TAG = b"JC2ITAB1"


@dataclass(frozen=True)
class FrontendVersion:
    asset_sha256: str
    script: int
    row_start: int
    row_register: int
    label_value: int
    label_argument: int
    label_writes: tuple

    @property
    def value_register(self):
        return self.row_register + 1


LEGACY_FRONTEND = FrontendVersion(FRONTEND_SHA256, FRONTEND_SCRIPT, ROW_START, 23, 3752, 25,
                                  (3760, 3767, 3774, 3781, 3788, 3794, 3801))
UPDATED_FRONTEND = FrontendVersion("63c3e3eb93253fff7d0278afba908ad6258ad383935fba411ca326390cba329a",
                                   0x64CB9, 3460, 35, 3341, 37,
                                   (3349, 3356, 3363, 3370, 3377, 3383, 3390))
COMPRESSED_FRONTENDS = {
    "pc0": ("25f75ef3823e45080ec4d45e56ee1c65a8985f94c41fdabc61c56339af9dd8a9", LEGACY_FRONTEND),
    "pc4": ("742d5f9e9fa1c42d52961098ee424bb18156bb913eb54abf770e91261aed5666", UPDATED_FRONTEND),
}


class InvalidAsset(ValueError):
    pass


def check(condition, message):
    if not condition:
        raise InvalidAsset(message)


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def pack_int(value):
    return struct.pack("<I", value)


def bundle_entry(tab, asset_hash=FRONTEND_BUNDLE_HASH):
    check(u32(tab, 0) == 2048, "invalid archive table alignment")
    entries = list(struct.iter_unpack("<III", tab[4:]))
    matches = [(4 + index * 12, offset, size) for index, (asset, offset, size) in enumerate(entries)
               if asset == asset_hash]
    check(len(matches) == 1, f"archive table does not contain exactly one asset {asset_hash:#x}")
    table_offset, offset, size = matches[0]
    check(all(address + length <= offset or address >= offset + size
              for asset, address, length in entries if asset != asset_hash),
          f"archive table contains an overlapping entry for asset {asset_hash:#x}")
    next_offset = min((address for _, address, _ in entries if address > offset), default=None)
    check(next_offset is not None, f"could not establish allocation for archive asset {asset_hash:#x}")
    return table_offset + 8, offset, size, next_offset - offset


def find_frontend_member(bundle):
    check(bundle[:12] == b"\x04\0\0\0SARC\x02\0\0\0", "unexpected frontend.bl archive format")
    directory_end = 16 + u32(bundle, 12)
    check(directory_end <= len(bundle), "invalid frontend.bl directory length")
    cursor = 16
    member = None
    previous_end = directory_end
    while cursor + 4 <= directory_end:
        name_length = u32(bundle, cursor)
        if not name_length:
            check(not any(bundle[cursor:directory_end]), "invalid frontend.bl directory padding")
            break
        entry_end = cursor + name_length + 12
        check(entry_end <= directory_end, "invalid frontend.bl directory entry")
        name = bundle[cursor + 4:entry_end - 8]
        offset, length = struct.unpack_from("<II", bundle, entry_end - 8)
        check(previous_end <= offset and offset + length <= len(bundle), "invalid frontend.bl member range")
        if name.lower() == b"frontend.agui":
            check(member is None, "frontend.bl contains duplicate FrontEnd.agui members")
            member = offset, length, entry_end - 4
        previous_end = offset + length
        cursor = entry_end
    check(member is not None and member[0] + member[1] == len(bundle),
          "FrontEnd.agui is not the final payload in frontend.bl")
    return member


def find_script_block(data, version=LEGACY_FRONTEND):
    check(data[8:16] == b"AnarkBGF", "invalid Anark asset signature")
    end = 0x20 + u32(data, 0x20)
    offset = 0x28
    script_block = None
    for _ in range(u32(data, 0x24)):
        size = u32(data, offset)
        check(24 <= size <= end - offset, "invalid Anark block size")
        if offset <= version.script < offset + size:
            script_block = offset
        offset += size
    check(offset == end and script_block is not None, "invalid Anark block table")
    size = u32(data, version.script - 4)
    check(version.script + size <= script_block + u32(data, script_block),
          "invalid Anark Lua attribute size")
    check(data[version.script:version.script + len(LUA_HEADER)] == LUA_HEADER,
          "unexpected Lua 5.0 chunk format")
    return script_block, size


@dataclass
class Prototype:
    constants: list
    children: list
    code: list
    has_line_debug: bool
    stack_offset: int
    constants_offset: int
    constants_end: int
    code_offset: int
    end: int


class LuaChunk:
    def __init__(self, data, start):
        self.data = data
        self.offset = start + len(LUA_HEADER)

    def integer(self):
        value = u32(self.data, self.offset)
        self.offset += 4
        return value

    def string(self):
        size = self.integer()
        if size == 0:
            return None
        start = self.offset
        self.offset += size
        return self.data[start:self.offset - 1]

    def constant(self):
        kind = self.data[self.offset]
        self.offset += 1
        if kind == 0:
            return None
        if kind == 3:
            value, = struct.unpack_from("<f", self.data, self.offset)
            self.offset += 4
            return value
        check(kind == 4, "unexpected Lua constant type")
        return self.string()

    def prototype(self):
        self.string()  # Source name
        self.offset += 8  # Line number and four byte-sized prototype fields
        stack_offset = self.offset - 1
        line_count = self.integer()
        self.offset += 4 * line_count
        local_count = self.integer()
        for _ in range(local_count):
            self.string()
            self.offset += 8
        for _ in range(self.integer()):
            self.string()

        constants_offset = self.offset
        constants = [self.constant() for _ in range(self.integer())]
        constants_end = self.offset
        children = [self.prototype() for _ in range(self.integer())]
        code_offset = self.offset
        code = [self.integer() for _ in range(self.integer())]
        return Prototype(constants, children, code, bool(line_count or local_count), stack_offset,
                         constants_offset, constants_end, code_offset, self.offset)


def lua_string(value):
    return bytes([4]) + pack_int(len(value) + 1) + value + b"\0"


def abx(opcode, register, operand):
    return opcode | operand << 6 | register << 24


def abc(opcode, register, operand_b, operand_c):
    return abx(opcode, register, operand_b << 9 | operand_c)


def row_instructions(constants, version):
    window = constants.index(20.0) + RK_CONSTANT
    code = []
    target = version.row_register
    value_reg = version.value_register
    for index, (label, action, _, _) in enumerate(TETHER_CONTROLS, ROW_INDEX):
        row = constants.index(float(index)) + RK_CONSTANT
        for table, value in ((b"line_org_txt", label), (b"keymap_action", action)):
            code.extend((
                abx(LOADK, target, constants.index(table)),
                abc(GETTABLE, target, 1, target),
                abc(GETTABLE, target, target, window),
                abx(LOADK, value_reg, constants.index(value)),
                abc(SETTABLE, target, row, value_reg),
            ))
    return code


def insert_instructions(code, position, instructions):
    def shifted(index):
        return index + (len(instructions) if index >= position else 0)

    adjusted = list(code)
    for pc, instruction in enumerate(code):
        if instruction & 63 in RELATIVE_BRANCHES:
            target = pc + 1 + ((instruction >> 6) & BX_MASK) - JUMP_BIAS
            offset = shifted(target) - shifted(pc) - 1 + JUMP_BIAS
            check(0 <= offset <= BX_MASK, "Lua branch exceeded the supported distance")
            adjusted[pc] = (instruction & ~(BX_MASK << 6)) | offset << 6
    return adjusted[:position] + instructions + adjusted[position:]


def remap_rows(setup, version):
    code = list(setup.code)
    target = version.row_register
    value_reg = version.value_register
    action_writes = range(version.row_start - 31, version.row_start, 5)
    for row, positions in enumerate(zip(version.label_writes, action_writes), ROW_INDEX):
        old_index = setup.constants.index(float(row)) + RK_CONSTANT
        new_index = setup.constants.index(float(row + len(TETHER_CONTROLS))) + RK_CONSTANT
        for pc in positions:
            check(code[pc] == abc(SETTABLE, target, old_index, value_reg), "unexpected General Controls row assignment")
            code[pc] = abc(SETTABLE, target, new_index, value_reg)
    return code


def replace_prototype(data, proto, constants, code, stack):
    check(not proto.has_line_debug, "frontend function contains unsupported Lua debug offsets")
    updated = bytes([stack]) + data[proto.stack_offset + 1:proto.constants_offset]
    updated += pack_int(len(proto.constants) + len(constants))
    updated += data[proto.constants_offset + 4:proto.constants_end] + b"".join(constants)
    updated += data[proto.constants_end:proto.code_offset]
    updated += pack_int(len(code)) + struct.pack(f"<{len(code)}I", *code)
    return updated


def patch_frontend(data, version=LEGACY_FRONTEND):
    block, script_size = find_script_block(data, version)
    root = LuaChunk(data, version.script).prototype()
    check(root.end == version.script + script_size, "Lua chunk length does not match the asset")
    setup = root.children[1]
    position = version.row_start
    value_reg = version.value_register
    check(setup.code[position - 2] == abx(LOADK, value_reg, setup.constants.index(b"GUI_PDA")) and
          setup.code[position + 2] == abx(LOADK, value_reg, setup.constants.index(b"line_org_txt")),
          "unexpected General Controls bytecode")

    labels_and_actions = [value for control in TETHER_CONTROLS for value in control[:2]]
    constants = setup.constants + labels_and_actions
    code = insert_instructions(remap_rows(setup, version), position, row_instructions(constants, version))
    setup_patch = replace_prototype(data, setup, [lua_string(value) for value in labels_and_actions],
                                    code, data[setup.stack_offset])
    result = bytearray(data[:setup.stack_offset] + setup_patch + data[setup.end:])
    increase = len(result) - len(data)
    for offset in (0x20, block, version.script - 4):
        struct.pack_into("<I", result, offset, u32(data, offset) + increase)
    verify_frontend(result, version, setup, root.children[16])
    return bytes(result)


def patch_label_probe(data, marker, version=LEGACY_FRONTEND):
    block, script_size = find_script_block(data, version)
    stock = LuaChunk(data, version.script).prototype()
    check(stock.end == version.script + script_size, "Lua chunk length does not match the asset")
    setup = stock.children[1]
    pc = version.label_value
    register = version.value_register
    check(setup.code[pc] == abc(GETTABLE, register, register, version.label_argument) and
          setup.code[pc + 1] == abc(SETTABLE, version.row_register, setup.constants.index(5.0) + RK_CONSTANT, register),
          "unexpected Grappling Hook label assignment")
    code = list(setup.code)
    code[pc] = abx(LOADK, register, len(setup.constants))
    replacement = replace_prototype(data, setup, (lua_string(marker),), code, data[setup.stack_offset])
    result = bytearray(data[:setup.stack_offset] + replacement + data[setup.end:])
    increase = len(result) - len(data)
    for offset in (0x20, block, version.script - 4):
        struct.pack_into("<I", result, offset, u32(data, offset) + increase)

    _, new_size = find_script_block(result, version)
    root = LuaChunk(result, version.script).prototype()
    update = root.children[1]
    check(root.end == version.script + new_size and update.constants == setup.constants + [marker] and
          update.code == code and root.children[16].code == stock.children[16].code,
          "label probe did not preserve the stock menu")
    return bytes(result)


def verify_frontend(data, version=LEGACY_FRONTEND, stock_setup=None, stock_render=None):
    _, script_size = find_script_block(data, version)
    root = LuaChunk(data, version.script).prototype()
    setup = root.children[1]
    row = row_instructions(setup.constants, version)
    pos = version.row_start
    check(root.end == version.script + script_size, "patched Lua chunk length does not match")
    check(setup.code[pos:pos + len(row)] == row, "native tether rows were not inserted")
    check(setup.code[pos - 37] == abx(LOADK, version.value_register, setup.constants.index(b"FIRE_GRAPPLE")),
          "native Grappling Hook row changed")
    pda_index = setup.constants.index(12.0 + len(TETHER_CONTROLS)) + RK_CONSTANT
    check(setup.code[pos - 1] == abc(SETTABLE, version.row_register, pda_index, version.value_register),
          "native PDA row was not retained")
    if stock_setup:
        check(setup.constants == stock_setup.constants + [value for control in TETHER_CONTROLS for value in control[:2]],
              "existing General Controls constants changed")
        check(setup.code == insert_instructions(remap_rows(stock_setup, version), pos, row),
              "unexpected General Controls bytecode change")
    if stock_render:
        render = root.children[16]
        check(render.constants == stock_render.constants and render.code == stock_render.code,
              "unexpected frontend renderer bytecode change")


def replace_bundle_member(bundle, patch, version=LEGACY_FRONTEND):
    offset, size, size_field = find_frontend_member(bundle)
    frontend = bundle[offset:offset + size]
    check(hashlib.sha256(frontend).hexdigest() == version.asset_sha256,
          "FrontEnd.agui does not match the supported Steam asset")
    patched = patch(frontend)
    return bundle[:size_field] + pack_int(len(patched)) + bundle[size_field + 4:offset] + patched


def patch_bundle(bundle, version=LEGACY_FRONTEND):
    patched = replace_bundle_member(bundle, lambda frontend: patch_frontend(frontend, version), version)
    verify_bundle(patched, bundle, version)
    return patched


def verify_bundle(bundle, stock, version=LEGACY_FRONTEND):
    offset, size, size_field = find_frontend_member(bundle)
    stock_offset, _, stock_size_field = find_frontend_member(stock)
    check(offset == stock_offset and size_field == stock_size_field and
          bundle[:size_field] == stock[:size_field] and
          bundle[size_field + 4:offset] == stock[size_field + 4:offset],
          "unrelated frontend.bl members or directory entries changed")
    verify_frontend(bundle[offset:offset + size], version)


def patch_live_frontend(packed, archive_name="pc4", probe=False):
    expected_hash, version = COMPRESSED_FRONTENDS[archive_name]
    check(hashlib.sha256(packed).hexdigest() == expected_hash,
          f"frontend.blz in {archive_name}.arc does not match the supported Steam asset")
    original = zlib.decompress(packed)
    if probe:
        marker = f"[{archive_name.upper()} BLZ] Grappling Hook".encode("ascii")
        bundle = replace_bundle_member(original, lambda asset: patch_label_probe(asset, marker, version), version)
    else:
        bundle = patch_bundle(original, version)
    result = zlib.compress(bundle, 6)
    check(zlib.decompress(result) == bundle, "compressed frontend failed roundtrip verification")
    return result


def stage_asset(dest, patched):
    if dest.exists():
        check(dest.read_bytes() == patched, f"refusing to replace a different {dest}")
    else:
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open("xb") as out:
            out.write(patched)
    check(dest.read_bytes() == patched, f"staged asset differs from the verified patch at {dest}")


def read_asset(archive, stem, asset_hash):
    _, offset, size, _ = bundle_entry((archive / f"{stem}.tab").read_bytes(), asset_hash)
    with (archive / f"{stem}.arc").open("rb") as source:
        return read_range(source, offset, size)


def patch_keyboard_map(data):
    check(hashlib.sha256(data).hexdigest() == KEYBOARD_MAP_SHA256, "unsupported stock keyboard map")
    key_property = bytes.fromhex("0c f0 35 79 03")
    action_property = bytes.fromhex("d3 cc 13 86 03")
    record_header = bytes.fromhex("01 05 00 02 00")
    pending = {record_id: (key, action) for _, action, key, record_id in TETHER_CONTROLS}
    keys = {key for key, _ in pending.values()}
    actions = {action for _, action in pending.values()}
    count = struct.unpack_from("<H", data, 12)[0]
    cursor = 14
    records = {}
    for _ in range(count):
        entry_id = u32(data, cursor)
        check(entry_id not in records and entry_id not in pending and
              data[cursor + 4:cursor + 14] == record_header + key_property,
              "unexpected keyboard map record")
        key_size = struct.unpack_from("<H", data, cursor + 14)[0]
        key_start = cursor + 16
        action_header = key_start + key_size
        check(data[key_start:action_header] not in keys, "default tether key is already mapped")
        check(data[action_header:action_header + 5] == action_property, "invalid keyboard map action")
        action_size = struct.unpack_from("<H", data, action_header + 5)[0]
        end = action_header + 7 + action_size
        check(data[action_header + 7:end] not in actions, "tether action already has a default")
        records[entry_id] = data[cursor:end]
        cursor = end
    check(cursor == len(data) and list(records) == sorted(records), "invalid keyboard map records")
    for entry_id, (key, action) in pending.items():
        records[entry_id] = (pack_int(entry_id) + record_header + key_property +
                             struct.pack("<H", len(key)) + key + action_property +
                             struct.pack("<H", len(action)) + action)
    return data[:12] + struct.pack("<H", len(records)) + b"".join(records[key] for key in sorted(records))


def stage_live_frontend(game, stage, probe):
    archive = game / "archives_win32"
    stock = read_asset(archive, "pc4", FRONTEND_COMPRESSED_HASH)
    frontend = stage / "dropzone" / "gui" / "frontend.blz"
    stage_asset(frontend, patch_live_frontend(stock, probe=probe))
    print(f"Verified native Controls {'label probe' if probe else 'tether control rows'} in {frontend}")
    if not probe:
        keyboard = stage / "dropzone" / "Settings" / "keymap_keyboard.bin"
        stage_asset(keyboard, patch_keyboard_map(read_asset(archive, "pc0", KEYBOARD_MAP_HASH)))
        print(f"Verified the tether defaults in {keyboard}")


@contextmanager
def exclusive_archive(path):
    import ctypes
    from ctypes import wintypes
    import msvcrt

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.argtypes = (wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID,
                                  wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE)
    kernel.CreateFileW.restype = wintypes.HANDLE
    handle = kernel.CreateFileW(str(path), 0xC0000000, 0, None, 3, 0x80, None)
    if handle == ctypes.c_void_p(-1).value:
        raise OSError(f"Could not lock {path}. Exit Just Cause 2 and close archive tools. "
                      f"{ctypes.WinError(ctypes.get_last_error())}")
    try:
        fd = msvcrt.open_osfhandle(handle, os.O_RDWR | os.O_BINARY)
    except OSError:
        kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
        kernel.CloseHandle(handle)
        raise
    with os.fdopen(fd, "r+b") as stream:
        yield stream


def read_range(stream, offset, size):
    stream.seek(offset)
    data = stream.read(size)
    check(len(data) == size, f"could not read the complete archive range at {offset:#x}")
    return data


def write_range(stream, offset, data):
    stream.seek(offset)
    check(stream.write(data) == len(data), f"could not write the complete archive range at {offset:#x}")
    stream.flush()
    os.fsync(stream.fileno())
    check(read_range(stream, offset, len(data)) == data, f"archive verification failed at {offset:#x}")


def replace_archive_ranges(tab, arc, tab_offset, arc_offset, previous_size, previous, size, replacement):
    try:
        write_range(arc, arc_offset, replacement)
        write_range(tab, tab_offset, pack_int(size))
    except (OSError, InvalidAsset, KeyboardInterrupt):
        try:
            write_range(arc, arc_offset, previous)
            write_range(tab, tab_offset, pack_int(previous_size))
        except (OSError, InvalidAsset) as error:
            raise InvalidAsset(f"Archive write and rollback failed. Keep the frontend backup. {error}") from error
        raise


def install_archive(tab, arc, backup_path, asset_hash=FRONTEND_BUNDLE_HASH,
                    stock_hash=FRONTEND_BUNDLE_SHA256, build=patch_bundle):
    tab_offset, arc_offset, size, capacity = bundle_entry(tab.read(), asset_hash)
    stock = read_range(arc, arc_offset, size)
    check(hashlib.sha256(stock).hexdigest() == stock_hash,
          "frontend is already modified. Restore the original archive before installing.")
    patched = build(stock)
    extent = max(size, len(patched))
    check(extent <= capacity, "patched frontend would overlap the next archive asset")
    original = read_range(arc, arc_offset, extent)
    replacement = patched + original[len(patched):]
    replacement_hash = hashlib.sha256(replacement).digest()
    backup = BACKUP_FORMAT.pack(BACKUP_TAG, tab_offset, arc_offset, size, len(patched), replacement_hash) + original
    if backup_path.exists():
        check(backup_path.read_bytes() == backup, f"refusing to replace a different backup at {backup_path}")
    else:
        with backup_path.open("xb") as out:
            out.write(backup)
            out.flush()
            os.fsync(out.fileno())
    check(backup_path.read_bytes() == backup, "archive backup verification failed")
    replace_archive_ranges(tab, arc, tab_offset, arc_offset, size, original, len(patched), replacement)
    print(f"Installed native Controls patch. Original archive bytes saved to {backup_path}")


def restore_archive(tab, arc, backup_path, asset_hash=FRONTEND_BUNDLE_HASH,
                    stock_hash=FRONTEND_BUNDLE_SHA256, build=patch_bundle):
    backup = backup_path.read_bytes()
    tag, tab_offset, arc_offset, stock_size, patch_size, patch_hash = BACKUP_FORMAT.unpack_from(backup)
    original = backup[BACKUP_FORMAT.size:]
    extent = max(stock_size, patch_size)
    check(tag == BACKUP_TAG and len(original) == extent and min(stock_size, patch_size) > 0 and
          hashlib.sha256(original[:stock_size]).hexdigest() == stock_hash,
          "invalid Independent Tether archive backup")
    current_tab, current_arc, current_size, capacity = bundle_entry(tab.read(), asset_hash)
    check((current_tab, current_arc) == (tab_offset, arc_offset) and extent <= capacity and
          current_size in (stock_size, patch_size), "archive table differs from the backup")
    current = read_range(arc, arc_offset, extent)
    if current != original and hashlib.sha256(current).digest() != patch_hash:
        patched = build(original[:stock_size])
        replacement = patched + original[len(patched):]
        check(len(patched) == patch_size and hashlib.sha256(replacement).digest() == patch_hash and
              all(actual in (stock, changed) for actual, stock, changed in zip(current, original, replacement)),
              "archive data differs from the backup and installed patch")
    if current != original or current_size != stock_size:
        replace_archive_ranges(tab, arc, tab_offset, arc_offset, current_size, current, stock_size, original)
    print(f"Verified the restored stock frontend archive. Backup kept at {backup_path}")


def apply_probe_edits(tab, arc, edits):
    applied = []
    try:
        for entry, previous_size, previous_data, new_size, new_data in edits:
            replace_archive_ranges(tab, arc, *entry, previous_size, previous_data, new_size, new_data)
            applied.append((entry, previous_size, previous_data, new_size, new_data))
    except (OSError, InvalidAsset):
        for entry, previous_size, previous_data, new_size, new_data in reversed(applied):
            replace_archive_ranges(tab, arc, *entry, new_size, new_data, previous_size, previous_data)
        raise


def make_probe(arc, tab_data, asset_hash, expected_hash, marker):
    tab_offset, arc_offset, size, capacity = bundle_entry(tab_data, asset_hash)
    stock = read_range(arc, arc_offset, size)
    check(hashlib.sha256(stock).hexdigest() == expected_hash, f"asset {asset_hash:#x} does not match stock")
    if asset_hash == FRONTEND_BUNDLE_HASH:
        replacement = replace_bundle_member(stock, lambda frontend: patch_label_probe(frontend, marker))
    else:
        replacement = patch_label_probe(stock, marker)
    check(len(replacement) <= capacity, f"probe for asset {asset_hash:#x} would overlap the next asset")
    original = read_range(arc, arc_offset, len(replacement))
    record = BACKUP_FORMAT.pack(BACKUP_TAG, tab_offset, arc_offset, size, len(replacement),
                                hashlib.sha256(replacement).digest()) + original
    return record, ((tab_offset, arc_offset), size, original, len(replacement), replacement)


def install_probe(tab, arc, backup_path):
    tab_data = tab.read()
    bundle = make_probe(arc, tab_data, FRONTEND_BUNDLE_HASH, FRONTEND_BUNDLE_SHA256, b"[BUNDLE] Grappling Hook")
    loose = make_probe(arc, tab_data, FRONTEND_LOOSE_HASH, FRONTEND_SHA256, b"[LOOSE] Grappling Hook")
    backup = bundle[0] + loose[0]
    if backup_path.exists():
        check(backup_path.read_bytes() == backup, f"refusing to replace a different probe backup at {backup_path}")
    else:
        with backup_path.open("xb") as out:
            out.write(backup)
            out.flush()
            os.fsync(out.fileno())
    check(backup_path.read_bytes() == backup, "probe backup verification failed")
    apply_probe_edits(tab, arc, (bundle[1], loose[1]))
    print(f"Installed native Controls label probe. Original archive bytes saved to {backup_path}")


def restore_probe(tab, arc, backup_path):
    backup = backup_path.read_bytes()
    tab_data = tab.read()
    edits = []
    cursor = 0
    for asset_hash, expected_hash in ((FRONTEND_BUNDLE_HASH, FRONTEND_BUNDLE_SHA256),
                                      (FRONTEND_LOOSE_HASH, FRONTEND_SHA256)):
        tag, tab_offset, arc_offset, stock_size, patch_size, patch_hash = BACKUP_FORMAT.unpack_from(backup, cursor)
        cursor += BACKUP_FORMAT.size
        original = backup[cursor:cursor + patch_size]
        cursor += patch_size
        check(tag == BACKUP_TAG and len(original) == patch_size and 0 < stock_size < patch_size and
              hashlib.sha256(original[:stock_size]).hexdigest() == expected_hash, "invalid Controls probe backup")
        current_tab, current_arc, current_size, capacity = bundle_entry(tab_data, asset_hash)
        check((current_tab, current_arc) == (tab_offset, arc_offset) and patch_size <= capacity and
              current_size in (stock_size, patch_size), f"pc1.tab differs from the probe backup for {asset_hash:#x}")
        current = read_range(arc, arc_offset, patch_size)
        check(current == original or hashlib.sha256(current).digest() == patch_hash,
              f"pc1.arc differs from the probe backup for {asset_hash:#x}")
        if current != original or current_size != stock_size:
            edits.append(((tab_offset, arc_offset), current_size, current, stock_size, original))
    check(cursor == len(backup), "unexpected data after the Controls probe backup")
    apply_probe_edits(tab, arc, edits)
    print(f"Verified both restored stock frontend records. Backup kept at {backup_path}")


def edit_stock_archive(game, operation, backup_name, stem):
    archive = game / "archives_win32"
    with exclusive_archive(archive / f"{stem}.tab") as tab, exclusive_archive(archive / f"{stem}.arc") as arc:
        operation(tab, arc, game / backup_name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path, help="Just Cause 2 install directory")
    parser.add_argument("stage", type=Path, nargs="?", help="Staging directory for the dropzone override")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--install-archive", action="store_true", help="Back up and patch the stock frontend archive")
    mode.add_argument("--restore-archive", action="store_true", help="Restore the stock frontend archive from backup")
    mode.add_argument("--install-probe", action="store_true", help="Mark the two stock frontend copies in Controls")
    mode.add_argument("--restore-probe", action="store_true", help="Restore both frontend copies from probe backup")
    mode.add_argument("--install-live-archive", action="store_true", help="Back up and patch the active pc4 frontend")
    mode.add_argument("--restore-live-archive", action="store_true", help="Restore the active pc4 frontend from backup")
    parser.add_argument("--probe", action="store_true", help="Use a frontend source marker instead of the release row")
    args = parser.parse_args()
    pc4_hash = COMPRESSED_FRONTENDS["pc4"][0]
    live_backup = LIVE_PROBE_BACKUP_NAME if args.probe else LIVE_BACKUP_NAME
    install_live = partial(install_archive, asset_hash=FRONTEND_COMPRESSED_HASH, stock_hash=pc4_hash,
                           build=partial(patch_live_frontend, probe=args.probe))
    restore_live = partial(restore_archive, asset_hash=FRONTEND_COMPRESSED_HASH, stock_hash=pc4_hash,
                           build=partial(patch_live_frontend, probe=args.probe))
    operations = ((args.install_archive, install_archive, BACKUP_NAME, "pc1"),
                  (args.restore_archive, restore_archive, BACKUP_NAME, "pc1"),
                  (args.install_probe, install_probe, PROBE_BACKUP_NAME, "pc1"),
                  (args.restore_probe, restore_probe, PROBE_BACKUP_NAME, "pc1"),
                  (args.install_live_archive, install_live, live_backup, "pc4"),
                  (args.restore_live_archive, restore_live, live_backup, "pc4"))
    archive_mode = next(((operation, backup, stem) for enabled, operation, backup, stem in operations if enabled), None)
    if (args.stage is None) == (archive_mode is None):
        parser.error("specify a staging directory or one archive operation")
    if args.probe and args.stage is None and not (args.install_live_archive or args.restore_live_archive):
        parser.error("--probe requires a staging directory or a live archive operation")
    try:
        if archive_mode is not None:
            edit_stock_archive(args.game, *archive_mode)
            return
        stage_live_frontend(args.game, args.stage, args.probe)
    except (OSError, ValueError, struct.error, zlib.error) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
