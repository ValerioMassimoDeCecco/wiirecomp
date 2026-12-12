from find_all_functions import parse_dol
import struct

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

# In BetterPi, vi_write_i2c is 0x8001815C.
# In Choices, let's see what video_init calls!
from trace_bootstrap import trace_calls
print("Choices video_init (0x80021284) calls:")
for a, is_bl, target, w in trace_calls(choices, 0x80021284, 100):
    print(f"  0x{a:08X}: {'bl' if is_bl else 'b '} 0x{target:08X}")
