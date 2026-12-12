import struct

def parse_signatures(path):
    sigs = []
    with open(path, 'r') as f:
        lines = f.readlines()
    sig_vals = {}
    sig_masks = {}
    for l in lines:
        l = l.strip()
        if l.startswith('static const uint32_t kSigV_'):
            name = l.split('kSigV_')[1].split('[')[0].strip()
            arr_str = l.split('{')[1].split('}')[0]
            vals = [int(x.strip(), 16) for x in arr_str.split(',') if x.strip()]
            sig_vals[name] = vals
        elif l.startswith('static const uint32_t kSigM_'):
            name = l.split('kSigM_')[1].split('[')[0].strip()
            arr_str = l.split('{')[1].split('}')[0]
            masks = [int(x.strip(), 16) for x in arr_str.split(',') if x.strip()]
            sig_masks[name] = masks
        elif l.startswith('{ "') and 'kSigV_' in l:
            # { "name", 0xaddr, count, kSigV_name, kSigM_name }
            parts = [p.strip() for p in l.replace('{', '').replace('}', '').split(',')]
            name = parts[0].replace('"', '')
            def_addr = int(parts[1], 16)
            cnt = int(parts[2])
            vname = parts[3].replace('kSigV_', '')
            mname = parts[4].replace('kSigM_', '')
            sigs.append({
                'name': name,
                'def_addr': def_addr,
                'count': cnt,
                'v': sig_vals.get(vname, []),
                'm': sig_masks.get(mname, [])
            })
    return sigs

sigs = parse_signatures('include/libogc_signatures.hpp')
print(f'Parsed {len(sigs)} signatures:')
for s in sigs:
    print(f"  {s['name']:<18} def: 0x{s['def_addr']:08X} len: {s['count']}")
