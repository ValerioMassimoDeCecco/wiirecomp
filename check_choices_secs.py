from find_all_functions import parse_dol
choices = parse_dol('boot(1).dol')

# Let's check which symbols or routines exist in Choices
print("Choices section sizes:")
for i, s in enumerate(choices['sections']):
    print(f"Sec {i}: {'TEXT' if s['isText'] else 'DATA'} @ 0x{s['addr']:08X}, size {len(s['data'])}")
