#!/usr/bin/env python3
# Find the enclosing Thumb function start for a target vaddr, by scanning backward for a
# push{...,lr} prologue and verifying a clean linear decode reaches the target without an
# intervening return. For firmware whose functions Ghidra left unanalyzed (reached only via
# function pointers); feed the result to Q1Force.java to force-create + decompile the function.
#
# Usage: FWBIN=firmware.bin [FWBASE=0x14000] findfn.py <target_vaddr_hex>
#   FWBASE is the image load address (file offset = vaddr - FWBASE):
#   0x14000 for the Touch Plus elk-app.bin (0x100 header), 0 for the Quest 1 syncboss.bin.
import os
import sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB, CS_MODE_LITTLE_ENDIAN

BIN = os.environ.get("FWBIN", "firmware.bin")
LOAD = int(os.environ.get("FWBASE", "0x14000"), 0)
data = open(BIN, "rb").read()

md = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_LITTLE_ENDIAN)
md.detail = False


def off(v):
    return v - LOAD


def is_prologue(v):
    o = off(v)
    if o < 0 or o + 1 >= len(data):
        return False
    hw = data[o] | (data[o + 1] << 8)
    # narrow push {..., lr}: 1011 010x xxxxxxxx with the LR bit set
    if (hw & 0xFE00) == 0xB400 and (hw & 0x0100):
        return True
    # wide push.w {..., lr} = stmdb sp!, {...} (E92D ....) with the LR bit (14) set
    if hw == 0xE92D and o + 3 < len(data):
        hw2 = data[o + 2] | (data[o + 3] << 8)
        if hw2 & 0x4000:
            return True
    return False


def decode_reaches(start, target, limit=0x800):
    o = off(start)
    end = min(len(data), o + limit)
    for insn in md.disasm(bytes(data[o:end]), start):
        if insn.address == target:
            return True
        if insn.address > target:
            return False
        # a function return before the target means this is the wrong start
        if insn.mnemonic == "pop" and "pc" in insn.op_str:
            return False
        if insn.mnemonic == "bx" and insn.op_str.strip() == "lr":
            return False
        if insn.mnemonic == "bxns":
            return False
    return False


def main():
    target = int(sys.argv[1], 16)
    cands = [v for back in range(2, 0x800, 2)
             for v in (target - back,)
             if is_prologue(v) and decode_reaches(v, target)]
    if cands:
        print(f"target 0x{target:x} -> enclosing start candidates: "
              + ", ".join(f"0x{c:x}" for c in sorted(cands, reverse=True)[:6]))
        print(f"BEST start = 0x{max(cands):x}")
    else:
        print(f"target 0x{target:x}: no prologue found (function may be larger than 0x800 bytes)")


if __name__ == "__main__":
    main()
