from find_all_functions import parse_dol, disassemble_range

choices = parse_dol('boot(1).dol')

print("=== Choices 0x8000CB40 to 0x8000CB80 ===")
for a, w in disassemble_range(choices, 0x8000CB40, 20):
    print(f"  0x{a:08X}: 0x{w:08X}")
