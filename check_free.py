from find_all_functions import parse_dol
import struct

betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')
choices = parse_dol('boot(1).dol')

def find_callers_of_fixed(dol, target_addr):
    callers = []
    for sec in dol['sections']:
        if not sec['isText']: continue
        for i in range(len(sec['data'])//4):
            w = struct.unpack('>I', sec['data'][i*4:i*4+4])[0]
            if ((w >> 26) & 0x3F) == 18:
                li = w & 0x03FFFFFC
                if li & 0x02000000:
                    li -= 0x04000000 # properly negative!
                pc = sec['addr'] + i*4
                t = (w & 0x03FFFFFC) if (w & 2) else (pc + li)
                if t == target_addr:
                    callers.append((pc, (w & 1) != 0, (w & 1) == 0))
    return callers

print("Betterpi callers of _free_r (0x80030588):")
for pc, is_bl, is_b in find_callers_of_fixed(betterpi, 0x80030588):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")

print("Betterpi callers of free (0x80031604):")
for pc, is_bl, is_b in find_callers_of_fixed(betterpi, 0x80031604):
    print(f"  0x{pc:08X} (bl={is_bl}, b={is_b})")
