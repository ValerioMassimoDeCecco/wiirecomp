import struct

def read_dol(path):
    with open(path, 'rb') as f:
        data = f.read()
    text_offsets = struct.unpack('>7I', data[0:28])
    data_offsets = struct.unpack('>11I', data[28:72])
    text_addrs = struct.unpack('>7I', data[72:100])
    data_addrs = struct.unpack('>11I', data[100:144])
    text_sizes = struct.unpack('>7I', data[144:172])
    data_sizes = struct.unpack('>11I', data[172:216])
    entry_point = struct.unpack('>I', data[0xE0:0xE4])[0]
    
    sections = []
    for i in range(7):
        if text_sizes[i] > 0:
            sections.append({
                'name': f'text{i}',
                'addr': text_addrs[i],
                'size': text_sizes[i],
                'offset': text_offsets[i],
                'data': data[text_offsets[i]:text_offsets[i]+text_sizes[i]]
            })
    for i in range(11):
        if data_sizes[i] > 0:
            sections.append({
                'name': f'data{i}',
                'addr': data_addrs[i],
                'size': data_sizes[i],
                'offset': data_offsets[i],
                'data': data[data_offsets[i]:data_offsets[i]+data_sizes[i]]
            })
    return entry_point, sections

entry_choices, secs_choices = read_dol('boot(1).dol')
print(f"Choices entry: 0x{entry_choices:08X}")
for s in secs_choices:
    print(f"  {s['name']}: 0x{s['addr']:08X} - 0x{s['addr']+s['size']:08X} ({s['size']} bytes)")

entry_pii, secs_pii = read_dol('channel-test/betterpii/apps/betterpii/boot.dol')
print(f"BetterPii entry: 0x{entry_pii:08X}")
for s in secs_pii:
    print(f"  {s['name']}: 0x{s['addr']:08X} - 0x{s['addr']+s['size']:08X} ({s['size']} bytes)")
