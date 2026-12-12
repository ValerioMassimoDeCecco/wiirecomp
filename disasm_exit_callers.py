from find_all_functions import parse_dol, disassemble_range

choices = parse_dol('boot(1).dol')

print("=== Choices 0x80003FD0 to 0x80004010 ===")
for a, w in disassemble_range(choices, 0x80003FD0, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")
