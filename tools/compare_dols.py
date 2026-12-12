import re
import struct

def parse_sigs():
    with open('include/libogc_signatures.hpp', 'r') as f:
        content = f.read()
    
    # parse arrays: static const uint32_t kSigV_foo[] = { ... };
    arrays = {}
    for m in re.finditer(r'static\s+const\s+uint32_t\s+(\w+)\[\]\s*=\s*\{([^}]+)\};', content):
        name = m.group(1)
        vals = [int(x.strip(), 16) for x in m.group(2).split(',') if x.strip()]
        arrays[name] = vals

    # parse table
    table = []
    for m in re.finditer(r'\{\s*"([^"]+)",\s*0x([0-9A-Fa-f]+),\s*(\d+),\s*(\w+),\s*(\w+)\s*\}', content):
        key = m.group(1)
        ref = int(m.group(2), 16)
        cnt = int(m.group(3))
        v_name = m.group(4)
        m_name = m.group(5)
        table.append((key, ref, cnt, arrays[v_name], arrays[m_name]))
    return table

def load_dol_text(path):
    with open(path, 'rb') as f:
        data = f.read()
    text_off = struct.unpack('>7I', data[0x00:0x1C])
    text_addr = struct.unpack('>7I', data[0x48:0x64])
    text_size = struct.unpack('>7I', data[0x90:0xAC])
    secs = []
    for i in range(7):
        if text_off[i] and text_size[i]:
            sec_data = data[text_off[i]:text_off[i]+text_size[i]]
            words = [struct.unpack('>I', sec_data[j:j+4])[0] for j in range(0, len(sec_data), 4)]
            secs.append((text_addr[i], words))
    return secs

sigs = parse_sigs()
print(f"Loaded {len(sigs)} signatures")

for name, dol_path in [("BetterPii", "channel-test/betterpii/apps/betterpii/boot.dol"), ("Choices boot(1)", "boot(1).dol")]:
    secs = load_dol_text(dol_path)
    matched = 0
    missing = []
    print(f"\n--- Testing {name} ---")
    for key, ref, cnt, val, mask in sigs:
        hits = []
        for base, words in secs:
            if len(words) < cnt:
                continue
            for i in range(len(words) - cnt + 1):
                ok = True
                for j in range(cnt):
                    if (words[i+j] & mask[j]) != val[j]:
                        ok = False
                        break
                if ok:
                    hits.append(base + i * 4)
        if len(hits) == 1:
            matched += 1
            # print(f"  MATCH {key}: 0x{hits[0]:08X} (ref 0x{ref:08X})")
        else:
            missing.append((key, len(hits)))
    print(f"Total matched: {matched}/{len(sigs)}")
    print(f"Missing/Ambiguous: {missing}")
