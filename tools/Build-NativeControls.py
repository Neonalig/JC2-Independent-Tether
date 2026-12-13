"""Build the native Release Tether row from the local JC2 frontend bundle."""

import argparse
from contextlib import contextmanager
from dataclasses import dataclass
import hashlib
import os
from pathlib import Path
import struct


FRONTEND_BUNDLE_HASH = 0x3128A725
FRONTEND_BUNDLE_SHA256 = "27ed9542be9c6365f9872b693a6b1bac148ae379cdb02899a24d71d71c86ae1f"
FRONTEND_SHA256 = "475e57d0bce9477c5057b5891856515a438e4a3ed6617a51fb0b531dba3bc7b0"
FRONTEND_SCRIPT = 0x4B135
ROW_START = 3871
ROW_INDEX = 6
ROW_LABEL = b"Release Tether"
ROW_ACTION = b"DETACH_GRAPPLE"
ROW_SPACING = 38.2
LUA_HEADER = bytes.fromhex("1b 4c 75 61 50 01 04 04 04 06 08 09 09 04 3b af ef 4b")

LOADK, GETTABLE, SETTABLE, MUL, JMP, EQ = 1, 6, 9, 14, 20, 21
RELATIVE_BRANCHES = {20, 28, 30}  # JMP, FORLOOP, TFORPREP in Lua 5.0
BX_MASK = 0x3FFFF
JUMP_BIAS = BX_MASK // 2
RK_CONSTANT = 250
BACKUP_NAME = "JC2IndependentTether.frontend.bak"
BACKUP_FORMAT = struct.Struct("<8sIIII32s")
BACKUP_TAG = b"JC2ITAB1"


class InvalidAsset(ValueError):
    pass


def check(condition, message):
    if not condition:
        raise InvalidAsset(message)


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def pack_int(value):
    return struct.pack("<I", value)


def bundle_entry(tab):
    check(u32(tab, 0) == 2048, "invalid pc1.tab archive alignment")
    entries = list(struct.iter_unpack("<III", tab[4:]))
    matches = [(4 + index * 12, offset, size) for index, (asset, offset, size) in enumerate(entries)
               if asset == FRONTEND_BUNDLE_HASH]
    check(len(matches) == 1, "pc1.tab does not contain exactly one frontend.bl")
    table_offset, offset, size = matches[0]
    check(all(address + length <= offset or address >= offset + size
              for asset, address, length in entries if asset != FRONTEND_BUNDLE_HASH),
          "pc1.tab has an overlapping frontend.bl entry")
    next_offset = min((address for _, address, _ in entries if address > offset), default=None)
    check(next_offset is not None, "could not establish frontend.bl allocation in pc1.arc")
    return table_offset + 8, offset, size, next_offset - offset


def read_frontend_bundle(game):
    archive = game / "archives_win32"
    _, offset, size, _ = bundle_entry((archive / "pc1.tab").read_bytes())
    with (archive / "pc1.arc").open("rb") as source:
        source.seek(offset)
        data = source.read(size)
    check(hashlib.sha256(data).hexdigest() == FRONTEND_BUNDLE_SHA256,
          "frontend.bl does not match the supported Steam asset")
    return data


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
        if name == b"FrontEnd.agui":
            check(member is None, "frontend.bl contains duplicate FrontEnd.agui members")
            member = offset, length, entry_end - 4
        previous_end = offset + length
        cursor = entry_end
    check(member is not None and member[0] + member[1] == len(bundle),
          "FrontEnd.agui is not the final payload in frontend.bl")
    return member


def find_script_block(data):
    check(data[8:16] == b"AnarkBGF", "invalid Anark asset signature")
    end = 0x20 + u32(data, 0x20)
    offset = 0x28
    script_block = None
    for _ in range(u32(data, 0x24)):
        size = u32(data, offset)
        check(24 <= size <= end - offset, "invalid Anark block size")
        if offset <= FRONTEND_SCRIPT < offset + size:
            script_block = offset
        offset += size
    check(offset == end and script_block is not None, "invalid Anark block table")
    size = u32(data, FRONTEND_SCRIPT - 4)
    check(FRONTEND_SCRIPT + size <= script_block + u32(data, script_block),
          "invalid Anark Lua attribute size")
    check(data[FRONTEND_SCRIPT:FRONTEND_SCRIPT + len(LUA_HEADER)] == LUA_HEADER,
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


def row_instructions(constants):
    window = constants.index(20.0) + RK_CONSTANT
    row = constants.index(float(ROW_INDEX)) + RK_CONSTANT
    code = []
    for table, value in ((b"line_org_txt", ROW_LABEL), (b"keymap_action", ROW_ACTION)):
        code.extend((
            abx(LOADK, 23, constants.index(table)),
            abc(GETTABLE, 23, 1, 23),
            abc(GETTABLE, 23, 23, window),
            abx(LOADK, 24, constants.index(value)),
            abc(SETTABLE, 23, row, 24),
        ))
    return code


def insert_instructions(code, position, instructions, prefix_target=False):
    def shifted(index):
        return index + (len(instructions) if index >= position else 0)

    adjusted = list(code)
    for pc, instruction in enumerate(code):
        if instruction & 63 in RELATIVE_BRANCHES:
            target = pc + 1 + ((instruction >> 6) & BX_MASK) - JUMP_BIAS
            new_target = position if prefix_target and target == position else shifted(target)
            offset = new_target - shifted(pc) - 1 + JUMP_BIAS
            check(0 <= offset <= BX_MASK, "Lua branch exceeded the supported distance")
            adjusted[pc] = (instruction & ~(BX_MASK << 6)) | offset << 6
    return adjusted[:position] + instructions + adjusted[position:]


def remap_rows(setup):
    code = list(setup.code)
    label_writes = (3760, 3767, 3774, 3781, 3788, 3794, 3801)
    action_writes = range(3840, 3871, 5)
    for row, positions in enumerate(zip(label_writes, action_writes), ROW_INDEX):
        old_index = setup.constants.index(float(row)) + RK_CONSTANT
        new_index = setup.constants.index(float(row + 1)) + RK_CONSTANT
        for pc in positions:
            check(code[pc] == abc(SETTABLE, 23, old_index, 24), "unexpected General Controls row assignment")
            code[pc] = abc(SETTABLE, 23, new_index, 24)
    return code


def spacing_instructions(render):
    normal = render.constants.index(41.400001525878906)
    window = render.constants.index(20.0) + RK_CONSTANT
    code = list(render.code)
    for pc, dest, value, scratch in ((155, 18, 15, 19), (134, 21, 21, 22)):
        check(code[pc] == abc(MUL, dest, value, normal + RK_CONSTANT), "unexpected row spacing calculation")
        code[pc] = abc(MUL, dest, value, scratch)
        instructions = [
            abx(LOADK, scratch, normal),
            abc(EQ, 0, 1, window),
            abx(JMP, 0, JUMP_BIAS + 1),
            abx(LOADK, scratch, len(render.constants)),
        ]
        code = insert_instructions(code, pc, instructions, prefix_target=True)
    return code


def replace_prototype(data, proto, constants, code, stack):
    check(not proto.has_line_debug, "frontend function contains unsupported Lua debug offsets")
    updated = bytes([stack]) + data[proto.stack_offset + 1:proto.constants_offset]
    updated += pack_int(len(proto.constants) + len(constants))
    updated += data[proto.constants_offset + 4:proto.constants_end] + b"".join(constants)
    updated += data[proto.constants_end:proto.code_offset]
    updated += pack_int(len(code)) + struct.pack(f"<{len(code)}I", *code)
    return updated


def patch_frontend(data):
    block, script_size = find_script_block(data)
    root = LuaChunk(data, FRONTEND_SCRIPT).prototype()
    check(root.end == FRONTEND_SCRIPT + script_size, "Lua chunk length does not match the asset")
    setup = root.children[1]
    check(setup.code[ROW_START - 2] == abx(LOADK, 24, setup.constants.index(b"GUI_PDA")) and
          setup.code[ROW_START + 2] == abx(LOADK, 24, setup.constants.index(b"line_org_txt")),
          "unexpected General Controls bytecode")

    constants = setup.constants + [ROW_LABEL, ROW_ACTION]
    code = insert_instructions(remap_rows(setup), ROW_START, row_instructions(constants))
    setup_patch = replace_prototype(data, setup, (lua_string(ROW_LABEL), lua_string(ROW_ACTION)),
                                    code, data[setup.stack_offset])
    render = root.children[16]
    render_patch = replace_prototype(data, render, (struct.pack("<Bf", 3, ROW_SPACING),),
                                     spacing_instructions(render), data[render.stack_offset])

    result = bytearray(data[:setup.stack_offset] + setup_patch + data[setup.end:render.stack_offset] +
                       render_patch + data[render.end:])
    increase = len(result) - len(data)
    for offset in (0x20, block, FRONTEND_SCRIPT - 4):
        struct.pack_into("<I", result, offset, u32(data, offset) + increase)
    verify_frontend(result, setup, render)
    return bytes(result)


def verify_frontend(data, stock_setup=None, stock_render=None):
    _, script_size = find_script_block(data)
    root = LuaChunk(data, FRONTEND_SCRIPT).prototype()
    setup = root.children[1]
    row = row_instructions(setup.constants)
    check(root.end == FRONTEND_SCRIPT + script_size, "patched Lua chunk length does not match")
    check(setup.code[ROW_START:ROW_START + len(row)] == row, "native release row was not inserted")
    check(setup.code[3834] == abx(LOADK, 24, setup.constants.index(b"FIRE_GRAPPLE")),
          "native Grappling Hook row changed")
    pda_index = setup.constants.index(13.0) + RK_CONSTANT
    check(setup.code[3870] == abc(SETTABLE, 23, pda_index, 24), "native PDA row was not retained")
    render = root.children[16]
    check(abs(render.constants[-1] - ROW_SPACING) < 0.001 and
          render.code[138] == abc(MUL, 21, 21, 22) and render.code[163] == abc(MUL, 18, 15, 19),
          "General Controls row spacing was not set")
    if stock_setup:
        check(setup.constants == stock_setup.constants + [ROW_LABEL, ROW_ACTION],
              "existing General Controls constants changed")
        check(setup.code == insert_instructions(remap_rows(stock_setup), ROW_START, row),
              "unexpected General Controls bytecode change")
    if stock_render:
        check(render.constants[:-1] == stock_render.constants and render.code == spacing_instructions(stock_render),
              "unexpected frontend renderer bytecode change")


def patch_bundle(bundle):
    offset, size, size_field = find_frontend_member(bundle)
    frontend = bundle[offset:offset + size]
    check(hashlib.sha256(frontend).hexdigest() == FRONTEND_SHA256,
          "FrontEnd.agui does not match the supported Steam asset")
    patched = patch_frontend(frontend)
    result = bundle[:size_field] + pack_int(len(patched)) + bundle[size_field + 4:offset] + patched
    verify_bundle(result, bundle)
    return result


def verify_bundle(bundle, stock):
    offset, size, size_field = find_frontend_member(bundle)
    stock_offset, _, stock_size_field = find_frontend_member(stock)
    check(offset == stock_offset and size_field == stock_size_field and
          bundle[:size_field] == stock[:size_field] and
          bundle[size_field + 4:offset] == stock[size_field + 4:offset],
          "unrelated frontend.bl members or directory entries changed")
    verify_frontend(bundle[offset:offset + size])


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
            raise InvalidAsset(f"Archive write and rollback failed. Keep {BACKUP_NAME}. {error}") from error
        raise


def install_archive(tab, arc, backup_path):
    tab_offset, arc_offset, size, capacity = bundle_entry(tab.read())
    stock = read_range(arc, arc_offset, size)
    check(hashlib.sha256(stock).hexdigest() == FRONTEND_BUNDLE_SHA256,
          "frontend.bl is already modified. Restore the original archive before installing.")
    patched = patch_bundle(stock)
    check(len(patched) <= capacity, "patched frontend.bl would overlap the next archive asset")
    original = read_range(arc, arc_offset, len(patched))
    replacement_hash = hashlib.sha256(patched).digest()
    backup = BACKUP_FORMAT.pack(BACKUP_TAG, tab_offset, arc_offset, size, len(patched), replacement_hash) + original
    if backup_path.exists():
        check(backup_path.read_bytes() == backup, f"refusing to replace a different backup at {backup_path}")
    else:
        with backup_path.open("xb") as out:
            out.write(backup)
            out.flush()
            os.fsync(out.fileno())
    check(backup_path.read_bytes() == backup, "archive backup verification failed")
    replace_archive_ranges(tab, arc, tab_offset, arc_offset, size, original, len(patched), patched)
    print(f"Installed native Release Tether row. Original archive bytes saved to {backup_path}")


def restore_archive(tab, arc, backup_path):
    backup = backup_path.read_bytes()
    tag, tab_offset, arc_offset, stock_size, patch_size, patch_hash = BACKUP_FORMAT.unpack_from(backup)
    original = backup[BACKUP_FORMAT.size:]
    check(tag == BACKUP_TAG and len(original) == patch_size and 0 < stock_size < patch_size and
          hashlib.sha256(original[:stock_size]).hexdigest() == FRONTEND_BUNDLE_SHA256,
          "invalid Independent Tether archive backup")
    patched = patch_bundle(original[:stock_size])
    check(len(patched) == patch_size and hashlib.sha256(patched).digest() == patch_hash,
          "the archive backup belongs to a different patch")
    current_tab, current_arc, current_size, capacity = bundle_entry(tab.read())
    check((current_tab, current_arc) == (tab_offset, arc_offset) and patch_size <= capacity and
          current_size in (stock_size, patch_size), "pc1.tab differs from the archive backup")
    current = read_range(arc, arc_offset, patch_size)
    check(all(actual in (stock, changed) for actual, stock, changed in zip(current, original, patched)),
          "pc1.arc differs from the archive backup and installed patch")
    if current != original or current_size != stock_size:
        replace_archive_ranges(tab, arc, tab_offset, arc_offset, current_size, current, stock_size, original)
    print(f"Verified the restored stock frontend archive. Backup kept at {backup_path}")


def edit_stock_archive(game, restore):
    archive = game / "archives_win32"
    with exclusive_archive(archive / "pc1.tab") as tab, exclusive_archive(archive / "pc1.arc") as arc:
        operation = restore_archive if restore else install_archive
        operation(tab, arc, game / BACKUP_NAME)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path, help="Just Cause 2 install directory")
    parser.add_argument("stage", type=Path, nargs="?", help="Staging directory for the dropzone override")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--install-archive", action="store_true", help="Back up and patch the stock frontend archive")
    mode.add_argument("--restore-archive", action="store_true", help="Restore the stock frontend archive from backup")
    args = parser.parse_args()
    if (args.stage is None) == (not args.install_archive and not args.restore_archive):
        parser.error("specify a staging directory, --install-archive, or --restore-archive")
    try:
        if args.stage is None:
            edit_stock_archive(args.game, args.restore_archive)
            return
        stock = read_frontend_bundle(args.game)
        patched = patch_bundle(stock)
        dest = args.stage / "dropzone" / "gui" / "frontend.bl"
        if dest.exists():
            check(dest.read_bytes() == patched, f"refusing to replace a different {dest}")
        else:
            dest.parent.mkdir(parents=True, exist_ok=True)
            with dest.open("xb") as out:
                out.write(patched)
        verify_bundle(dest.read_bytes(), stock)
        print(f"Verified native Release Tether row in {dest}")
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
