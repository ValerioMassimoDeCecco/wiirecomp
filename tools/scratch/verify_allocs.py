from find_all_functions import parse_dol, disassemble_range
from check_free import find_callers_of_fixed

choices = parse_dol('boot(1).dol')

# Let's inspect 0x80039070 to 0x800390B0 (malloc)
print("=== Choices malloc (around 0x80039070) ===")
for a, w in disassemble_range(choices, 0x80039070, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")

# Let's inspect 0x80037A50 to 0x80037A80 (_calloc_r)
print("=== Choices _calloc_r (around 0x80037A50) ===")
for a, w in disassemble_range(choices, 0x80037A50, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")

# Let's find callers to 0x80037A54 (_calloc_r)
print("=== Choices callers to _calloc_r ===")
for pc, is_bl, is_b in find_callers_of_fixed(choices, 0x80037A54):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")

# Let's inspect around 0x800390A8 (free?)
print("=== Choices after malloc (0x800390A8) ===")
for a, w in disassemble_range(choices, 0x800390A8, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")
