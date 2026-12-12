with open('recompiled_game.cpp', 'r') as f:
    text = f.read()

funcs_to_check = [
    '0x80036718', '0x80036750', '0x800367B0', '0x800368FC',
    '0x8003697C', '0x800369BC', '0x80036CB4', '0x80036D14',
    '0x800373D0', '0x80037410', '0x8003741C', '0x800375EC',
    '0x8003760C', '0x80037610', '0x800377BC', '0x800377D0',
    '0x800378D4', '0x80037B4C', '0x80037B8C', '0x80037B90'
]

for fn in funcs_to_check:
    key = f'// Function at {fn}'
    idx = text.find(key)
    if idx != -1:
        end = text.find('\n// Function at ', idx + 10)
        body = text[idx:end] if end != -1 else text[idx:idx+800]
        lines = [l.strip() for l in body.splitlines() if l.strip() and not l.strip().startswith('void Func_') and not l.strip().startswith('ctx->pc') and not l.strip().startswith('if (g_Mod') and not l.strip().startswith('// Function at')]
        print(f"=== {fn} ({len(lines)} instrs) ===")
        for l in lines[:6]:
            print(f"  {l}")
