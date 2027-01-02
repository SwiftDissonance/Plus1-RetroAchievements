#!/usr/bin/env python3
"""The stand-ins tools/test_android.sh plays: <folder>/disc.iso, a disc whose program is a module of zeros
but for "return", and
<folder>/game.c, its "game code", which sets the screen and waits. Nothing here is from the game. MIT License."""
import struct
import sys

LO, END, SECTOR = 0x08804000, 0x08DFC180, 2048
ENTRY = LO + 0x38                                   # before the part whose hash the app checks


def eboot():
    info = b"\0\0\x01\x01" + b"standin".ljust(28, b"\0") + struct.pack("<I", 0x08900000) + bytes(16)
    names = b"\0.shstrtab\0.rodata.sceModuleInfo\0"
    size = END - LO
    at = 4096
    sections = at + size + len(names)
    head = b"\x7fELF\x01\x01\x01" + bytes(9) + struct.pack("<HHIIIIIHHHHHH", 2, 8, 1, ENTRY, 52, sections, 0, 52, 32, 1, 40, 3, 1)
    load = struct.pack("<8I", 1, at, LO, LO, size, size, 5, 4)
    table = bytes(40) + struct.pack("<10I", 1, 3, 0, 0, at + size, len(names), 0, 0, 1, 0) \
        + struct.pack("<10I", 11, 1, 2, LO, at, len(info), 0, 0, 4, 0)
    return (head + load).ljust(at, b"\0") + (info.ljust(ENTRY - LO, b"\0") + struct.pack("<II", 0x03E00008, 0)).ljust(size, b"\0") + names + table


def disc(program):
    iso = bytearray(SECTOR * 30)

    def both(p, v):
        struct.pack_into("<I", iso, p, v)
        struct.pack_into(">I", iso, p + 4, v)

    def entry(p, name, sector, size, folder):
        n = (33 + len(name) + 1) & ~1
        iso[p] = n
        both(p + 2, sector)
        both(p + 10, size)
        iso[p + 25] = 2 if folder else 0
        iso[p + 28] = iso[p + 31] = 1
        iso[p + 32] = len(name)
        iso[p + 33:p + 33 + len(name)] = name
        return p + n

    def folder(sector, parent):
        return entry(entry(sector * SECTOR, b"\0", sector, SECTOR, True), b"\1", parent, SECTOR, True)

    v = 16 * SECTOR
    iso[v:v + 7] = b"\x01CD001\x01"
    both(v + 80, 30 + (len(program) + SECTOR - 1) // SECTOR)
    entry(v + 156, b"\0", 18, SECTOR, True)
    iso[v + SECTOR:v + SECTOR + 7] = b"\xffCD001\x01"
    entry(entry(folder(18, 18), b"PSP_GAME", 19, SECTOR, True), b"UMD_DATA.BIN", 21, 48, False)
    entry(folder(19, 18), b"SYSDIR", 20, SECTOR, True)
    entry(folder(20, 19), b"EBOOT.BIN", 30, len(program), False)
    iso[21 * SECTOR:21 * SECTOR + 48] = b"NPJH-50332|0000000000000000|0001|G".ljust(48)
    return bytes(iso) + program.ljust(-(-len(program) // SECTOR) * SECTOR, b"\0")


GAME = """#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
static void game(void) {
    psp_cpu.r[4] = 0x04000000u; psp_cpu.r[5] = 512; psp_cpu.r[6] = 3; psp_cpu.r[7] = 0;
    psp_hle_call(0x289D82FEu);      /* sceDisplaySetFrameBuf */
    for (;;) psp_sched_wait_vblank(0);
}
void psp_recomp_register(void) { psp_register(0x%08Xu, game); }
"""

if __name__ == "__main__":
    with open(sys.argv[1] + "/disc.iso", "wb") as f:
        f.write(disc(eboot()))
    with open(sys.argv[1] + "/game.c", "w") as f:
        f.write(GAME % ENTRY)
