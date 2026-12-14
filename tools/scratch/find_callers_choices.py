from find_all_functions import parse_dol
from check_free import find_callers_of_fixed

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

# In Choices, _malloc_r is 0x80037B8C
print("Choices callers to _malloc_r (0x80037B8C):")
for pc, is_bl, is_b in find_callers_of_fixed(choices, 0x80037B8C):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")
