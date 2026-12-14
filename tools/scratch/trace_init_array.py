from find_all_functions import parse_dol, disassemble_range
from trace_bootstrap import trace_calls

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

print("=== Choices 0x80044E80 (__libc_init_array) calls ===")
for a, is_bl, target, w in trace_calls(choices, 0x80044E80, 40):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X}")

print("=== BetterPi 0x8003D780 (init_array) calls ===")
for a, is_bl, target, w in trace_calls(betterpi, 0x8003D780, 40):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X}")
