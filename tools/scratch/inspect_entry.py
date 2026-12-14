import struct
from find_all_functions import parse_dol, read_u32_at, disassemble_range

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

print("=== BetterPi entry 0x80004000 ===")
for a, w in disassemble_range(betterpi, 0x80004000, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")

print("=== Choices entry 0x80003F00 ===")
for a, w in disassemble_range(choices, 0x80003F00, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")
