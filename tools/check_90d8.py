with open('recompiled_game.cpp', 'r') as f:
    text = f.read()

idx = text.find('// Function at 0x800390D8')
print(text[idx:idx+1000])
