"""Build the native Release Tether row from the local JC2 frontend bundle."""

import argparse
from dataclasses import dataclass
import hashlib
from pathlib import Path
import struct


FRONTEND_BUNDLE_HASH = 0x3128A725
FRONTEND_BUNDLE_SHA256 = "27ed9542be9c6365f9872b693a6b1bac148ae379cdb02899a24d71d71c86ae1f"
FRONTEND_SHA256 = "475e57d0bce9477c5057b5891856515a438e4a3ed6617a51fb0b531dba3bc7b0"
FRONTEND_SCRIPT = 0x4B135
ROW_START = 3871
ROW_LABEL = b"Release Tether"
ROW_ACTION = b"DETACH_GRAPPLE"
LUA_HEADER = bytes.fromhex("1b 4c 75 61 50 01 04 04 04 06 08 09 09 04 3b af ef 4b")

LOADK, GETTABLE, SETTABLE = 1, 6, 9
RELATIVE_BRANCHES = {20, 28, 30}  # JMP, FORLOOP, TFORPREP in Lua 5.0
BX_MASK = 0x3FFFF
JUMP_BIAS = BX_MASK // 2
RK_CONSTANT = 250


class InvalidAsset(ValueError):
    pass


def check(condition, message):
    if not condition:
        raise InvalidAsset(message)


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def pack_int(value):
    return struct.pack("<I", value)


def read_frontend_bundle(game):
    archive = game / "archives_win32"
    tab = (archive / "pc1.tab").read_bytes()
    entry = next((entry for entry in struct.iter_unpack("<III", tab[4:])
                  if entry[0] == FRONTEND_BUNDLE_HASH), None)
    check(entry is not None, "pc1.tab does not contain frontend.bl")
    _, offset, size = entry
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
        return Prototype(constants, children, code, bool(line_count or local_count),
                         constants_offset, constants_end, code_offset, self.offset)


def lua_string(value):
    return bytes([4]) + pack_int(len(value) + 1) + value + b"\0"


def abx(opcode, register, operand):
    return opcode | operand << 6 | register << 24


def abc(opcode, register, operand_b, operand_c):
    return abx(opcode, register, operand_b << 9 | operand_c)


def row_instructions(constants):
    window = constants.index(20.0) + RK_CONSTANT
    row = constants.index(13.0) + RK_CONSTANT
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


def insert_row(code, row):
    def shifted(position):
        return position + (len(row) if position >= ROW_START else 0)

    adjusted = list(code)
    for pc, instruction in enumerate(code):
        if instruction & 63 in RELATIVE_BRANCHES:
            target = pc + 1 + ((instruction >> 6) & BX_MASK) - JUMP_BIAS
            offset = shifted(target) - shifted(pc) - 1 + JUMP_BIAS
            check(0 <= offset <= BX_MASK, "Lua branch exceeded the supported distance")
            adjusted[pc] = (instruction & ~(BX_MASK << 6)) | offset << 6
    return adjusted[:ROW_START] + row + adjusted[ROW_START:]


def patch_frontend(data):
    block, script_size = find_script_block(data)
    root = LuaChunk(data, FRONTEND_SCRIPT).prototype()
    check(root.end == FRONTEND_SCRIPT + script_size, "Lua chunk length does not match the asset")
    setup = root.children[1]
    check(not setup.has_line_debug, "General Controls contains unsupported Lua debug offsets")
    check(setup.code[ROW_START - 2] == abx(LOADK, 24, setup.constants.index(b"GUI_PDA")) and
          setup.code[ROW_START + 2] == abx(LOADK, 24, setup.constants.index(b"line_org_txt")),
          "unexpected General Controls bytecode")

    constants = setup.constants + [ROW_LABEL, ROW_ACTION]
    new_constants = lua_string(ROW_LABEL) + lua_string(ROW_ACTION)
    code = insert_row(setup.code, row_instructions(constants))
    increase = len(new_constants) + 4 * (len(code) - len(setup.code))

    result = bytearray(data[:setup.constants_offset])
    result += pack_int(len(constants))
    result += data[setup.constants_offset + 4:setup.constants_end]
    result += new_constants
    result += data[setup.constants_end:setup.code_offset]
    result += pack_int(len(code))
    result += struct.pack(f"<{len(code)}I", *code)
    result += data[setup.end:]
    for offset in (0x20, block, FRONTEND_SCRIPT - 4):
        struct.pack_into("<I", result, offset, u32(data, offset) + increase)
    verify_frontend(result, setup)
    return bytes(result)


def verify_frontend(data, stock_setup=None):
    _, script_size = find_script_block(data)
    root = LuaChunk(data, FRONTEND_SCRIPT).prototype()
    setup = root.children[1]
    row = row_instructions(setup.constants)
    check(root.end == FRONTEND_SCRIPT + script_size, "patched Lua chunk length does not match")
    check(setup.code[ROW_START:ROW_START + len(row)] == row, "native release row was not inserted")
    check(setup.code[3834] == abx(LOADK, 24, setup.constants.index(b"FIRE_GRAPPLE")),
          "native Grappling Hook row changed")
    if stock_setup:
        check(setup.constants == stock_setup.constants + [ROW_LABEL, ROW_ACTION],
              "existing General Controls constants changed")
        check(setup.code == insert_row(stock_setup.code, row), "unexpected General Controls bytecode change")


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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", type=Path, help="Just Cause 2 install directory")
    parser.add_argument("stage", type=Path, help="Staging directory for the dropzone override")
    args = parser.parse_args()
    try:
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
