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
        'raw': data
    }

def read_u32(sec, off):
    return struct.unpack('>I', sec['data'][off:off+4])[0]

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

print(f"Choices entry: 0x{choices['entry']:08X}")
print(f"BetterPi entry: 0x{betterpi['entry']:08X}")
