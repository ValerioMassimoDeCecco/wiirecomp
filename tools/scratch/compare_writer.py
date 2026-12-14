from find_all_functions import parse_dol, disassemble_range

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

print("=== Choices 0x8004763C ===")
for a, w in disassemble_range(choices, 0x8004763C, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")

print("=== BetterPi 0x8003D6C4 ===")
for a, w in disassemble_range(betterpi, 0x8003D6C4, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")
