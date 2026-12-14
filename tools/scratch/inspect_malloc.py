from find_all_functions import parse_dol, read_u32_at, disassemble_range
from trace_bootstrap import trace_calls

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

print("=== BetterPi _malloc_r (0x8003064C) calls ===")
for a, is_bl, target, w in trace_calls(betterpi, 0x8003064C, 500):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X}")

print("=== Choices _malloc_r (0x80037B8C) calls ===")
for a, is_bl, target, w in trace_calls(choices, 0x80037B8C, 500):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X}")
