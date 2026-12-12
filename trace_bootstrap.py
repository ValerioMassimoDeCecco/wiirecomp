import struct
from find_all_functions import parse_dol, read_u32_at, disassemble_range

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

def trace_calls(dol, start, length=64):
    calls = []
    for i in range(length):
        a = start + i*4
        w = read_u32_at(dol, a)
        if w is None: break
        if ((w >> 26) & 0x3F) == 18: # b, bl, ba, bla
            li = w & 0x03FFFFFC
            if li & 0x02000000: li |= 0xFC000000
            target = li if (w & 2) else (a + li)
            calls.append((a, w & 1, target, w))
    return calls

print("=== Calls from Choices crt0 (0x80003F00) ===")
for a, is_bl, target, w in trace_calls(choices, 0x80003F00, 32):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X} (raw 0x{w:08X})")

print("=== Calls from Choices 0x80004000 (bootstrap) ===")
for a, is_bl, target, w in trace_calls(choices, 0x80004000, 32):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X} (raw 0x{w:08X})")

print("=== Disassembly of Choices 0x80004000 ===")
for a, w in disassemble_range(choices, 0x80004000, 24):
    print(f"  0x{a:08X}: 0x{w:08X}")
