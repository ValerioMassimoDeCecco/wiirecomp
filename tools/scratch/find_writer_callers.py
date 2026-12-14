from find_all_functions import parse_dol
from check_free import find_callers_of_fixed

choices = parse_dol('boot(1).dol')

print("Choices callers to _write_r (0x8000CAF4):")
for pc, is_bl, is_b in find_callers_of_fixed(choices, 0x8000CAF4):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")
