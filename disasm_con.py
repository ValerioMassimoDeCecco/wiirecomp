from find_all_functions import parse_dol, disassemble_range
from trace_bootstrap import trace_calls

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

print("=== Choices 0x800075F0 ===")
for a, w in disassemble_range(choices, 0x800075F0, 16):
    print(f"  0x{a:08X}: 0x{w:08X}")

print("=== Choices 0x800075F0 calls ===")
for a, is_bl, target, w in trace_calls(choices, 0x800075F0, 40):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X}")
