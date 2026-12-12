from find_all_functions import parse_dol
from check_free import find_callers_of_fixed

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

print("Choices callers to exit (0x800470C0):")
for pc, is_bl, is_b in find_callers_of_fixed(choices, 0x800470C0):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")

print("Betterpi callers to exit (0x800329A4):")
for pc, is_bl, is_b in find_callers_of_fixed(betterpi, 0x800329A4):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")
