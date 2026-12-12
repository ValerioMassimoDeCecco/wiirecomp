from find_all_functions import parse_dol, read_u32_at, disassemble_range
from trace_bootstrap import trace_calls

choices = parse_dol('boot(1).dol')

print("=== Choices main() calls (0x8000403C to 0x80004180) ===")
for a, is_bl, target, w in trace_calls(choices, 0x8000403C, 64):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X} (raw 0x{w:08X})")
