from find_all_functions import parse_dol, disassemble_range

betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

print("=== BetterPi 0x8001C570 to 0x8001C620 ===")
for a, w in disassemble_range(betterpi, 0x8001C570, 44):
    print(f"  0x{a:08X}: 0x{w:08X}")
