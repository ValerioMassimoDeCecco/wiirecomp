import struct

def parse_dol(path):
    with open(path, 'rb') as f:
        data = f.read()
    text_offsets = struct.unpack('>7I', data[0:28])
    data_offsets = struct.unpack('>11I', data[28:72])
    text_addrs = struct.unpack('>7I', data[72:100])
    data_addrs = struct.unpack('>11I', data[100:144])
    text_sizes = struct.unpack('>7I', data[144:172])
    data_sizes = struct.unpack('>11I', data[172:216])
    bss_addr, bss_size, entry = struct.unpack('>3I', data[216:228])
    
    sections = []
    for i in range(7):
        if text_sizes[i] > 0:
            off = text_offsets[i]
            sz = text_sizes[i]
            sections.append({
                'isText': True,
                'addr': text_addrs[i],
                'data': data[off:off+sz]
            })
    for i in range(11):
        if data_sizes[i] > 0:
            off = data_offsets[i]
            sz = data_sizes[i]
            sections.append({
                'isText': False,
                'addr': data_addrs[i],
                'data': data[off:off+sz]
            })
    return {
        'entry': entry,
        'bss_addr': bss_addr,
        'bss_size': bss_size,
        'sections': sections,
    }

def read_u32_at(dol, addr):
    for sec in dol['sections']:
        if sec['addr'] <= addr < sec['addr'] + len(sec['data']):
            off = addr - sec['addr']
            return struct.unpack('>I', sec['data'][off:off+4])[0]
    return None

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

def disassemble_range(dol, start, count):
    res = []
    for i in range(count):
        addr = start + i*4
        w = read_u32_at(dol, addr)
        if w is None: break
        res.append((addr, w))
    return res

print("=== Disassembly of betterpi functions ===")
for name, addr in [('abort', 0x8002ED58), ('init_user_rt', 0x80005634), ('register_frame', 0x8003A084),
                   ('vi_write_i2c', 0x8001815C), ('video_init', 0x800197F8), ('con_initex', 0x800187F4),
                   ('lwp_dispatch_a', 0x80016BF0), ('lwp_dispatch_b', 0x80016C78), ('lwp_misc', 0x800255BC),
                   ('ipc_a', 0x8001C5E0), ('ipc_b', 0x8001C57C), ('wpad_d', 0x80007904)]:
    print(f"--- {name} (0x{addr:08X}) ---")
    for a, w in disassemble_range(betterpi, addr, 8):
        print(f"  0x{a:08X}: 0x{w:08X}")
