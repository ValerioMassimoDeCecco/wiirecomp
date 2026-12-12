from find_all_functions import parse_dol, disassemble_range
from check_free import find_callers_of_fixed

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

# In Choices, write_r is 0x8004763C. Who calls write_r in Choices?
print("Choices callers to _write_r (0x8004763C):")
for pc, is_bl, is_b in find_callers_of_fixed(choices, 0x8004763C):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")

# In BetterPi, write_r is 0x8003D6C4. Who calls write_r in BetterPi?
print("BetterPi callers to _write_r (0x8003D6C4):")
for pc, is_bl, is_b in find_callers_of_fixed(betterpi, 0x8003D6C4):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")
