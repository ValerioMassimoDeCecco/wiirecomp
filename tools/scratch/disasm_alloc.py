from find_all_functions import parse_dol, disassemble_range

betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')
choices = parse_dol('boot(1).dol')

print("=== BetterPi free (0x80031604) ===")
for a, w in disassemble_range(betterpi, 0x80031604, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")

print("=== BetterPi malloc (0x800315D4) ===")
for a, w in disassemble_range(betterpi, 0x800315D4, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")
