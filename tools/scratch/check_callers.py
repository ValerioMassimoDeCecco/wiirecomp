from find_all_functions import parse_dol, read_u32_at, disassemble_range
from trace_bootstrap import trace_calls
import struct

betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')
choices = parse_dol('boot(1).dol')

def find_callers_of(dol, target_addr):
    callers = []
    for sec in dol['sections']:
        if not sec['isText']: continue
        for i in range(len(sec['data'])//4):
            w = struct.unpack('>I', sec['data'][i*4:i*4+4])[0]
            if ((w >> 26) & 0x3F) == 18:
                li = w & 0x03FFFFFC
                if li & 0x02000000: li |= 0xFC000000
                pc = sec['addr'] + i*4
                t = li if (w & 2) else (pc + li)
                if t == target_addr:
                    callers.append((pc, w & 1))
    return callers

print("Betterpi callers of vi_write_i2c (0x8001815C):")
for pc, is_bl in find_callers_of(betterpi, 0x8001815C):
    print(f"  0x{pc:08X} (bl={is_bl})")
