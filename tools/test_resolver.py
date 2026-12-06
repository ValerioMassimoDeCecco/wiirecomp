import re
import struct

def parse_sigs():
    with open('include/libogc_signatures.hpp', 'r') as f: content = f.read()
    arrays = {}
    for m in re.finditer(r'static\s+const\s+uint32_t\s+(\w+)\[\]\s*=\s*\{([^}]+)\};', content):
        arrays[m.group(1)] = [int(x.strip(), 16) for x in m.group(2).split(',') if x.strip()]
    table = []
    for m in re.finditer(r'\{\s*"([^"]+)",\s*0x([0-9A-Fa-f]+),\s*(\d+),\s*(\w+),\s*(\w+)\s*\}', content):
        table.append((m.group(1), int(m.group(2), 16), int(m.group(3)), arrays[m.group(4)], arrays[m.group(5)]))
    return table

def load_dol(path):
    with open(path, 'rb') as f: data = f.read()
    text_off = struct.unpack('>7I', data[0x00:0x1C])
    text_addr = struct.unpack('>7I', data[0x48:0x64])
    text_size = struct.unpack('>7I', data[0x90:0xAC])
    data_off = struct.unpack('>11I', data[0x1C:0x48])
    data_addr = struct.unpack('>11I', data[0x64:0x90])
    data_size = struct.unpack('>11I', data[0xAC:0xD8])
    
    text_secs = []
    for i in range(7):
        if text_off[i] and text_size[i]:
            sec_data = data[text_off[i]:text_off[i]+text_size[i]]
            words = [struct.unpack('>I', sec_data[j:j+4])[0] for j in range(0, len(sec_data), 4)]
            text_secs.append((text_addr[i], words))
            
    data_secs = []
    for i in range(11):
        if data_off[i] and data_size[i]:
            sec_data = data[data_off[i]:data_off[i]+data_size[i]]
            data_secs.append((data_addr[i], data_off[i], sec_data))
            
    return data, text_secs, data_secs

def run_resolver(path):
    sigs = parse_sigs()
    raw_data, text_secs, data_secs = load_dol(path)
    res = {}
    missing = []
    ambiguous = []
    
    for key, ref, cnt, val, mask in sigs:
        hits = []
        for base, words in text_secs:
            if len(words) < cnt: continue
            for i in range(len(words) - cnt + 1):
                ok = True
                for j in range(cnt):
                    if (words[i+j] & mask[j]) != val[j]:
                        ok = False
                        break
                if ok: hits.append(base + i*4)
        if len(hits) == 1:
            res[key] = hits[0]
        elif len(hits) == 0:
            missing.append(key)
        else:
            ambiguous.append((key, len(hits)))
            
    def mark(key, a):
        res[key] = a
        if key in missing: missing.remove(key)
        
    # Fallback 1: video_setnextfb
    if 'video_setnextfb' not in res:
        for base, words in text_secs:
            for i in range(len(words) - 3):
                w1, w2, w3 = words[i], words[i+1], words[i+2]
                if w1 == 0x39200001 and (w2 & 0xFFFF0000) == 0x906A0000 and (w3 & 0xFFFF0000) == 0x912D0000:
                    cur = i
                    while cur > 0 and (words[cur] & 0xFFFF0000) != 0x94210000: cur -= 1
                    if (words[cur] & 0xFFFF0000) == 0x94210000:
                        mark('video_setnextfb', base + cur*4)
                        break

    # Fallback 2: video_waitvsync
    if 'video_waitvsync' not in res:
        for base, words in text_secs:
            for i in range(len(words) - 3):
                w1, w2, w3 = words[i], words[i+1], words[i+2]
                if (w1 & 0xFFFF0000) == 0x812D0000 and (w2 & 0xFFFF07FF) == 0x7C090040 and (w3 & 0xFFFF0003) == 0x41820000 and (w3 & 0x8000) != 0:
                    cur = i
                    while cur > 0 and (words[cur] & 0xFFFF0000) != 0x94210000: cur -= 1
                    if (words[cur] & 0xFFFF0000) == 0x94210000:
                        mark('video_waitvsync', base + cur*4)
                        break

    # Fallback 3: arena1lo / arena1hi
    if 'arena1lo' not in res or 'arena1hi' not in res:
        for base, words in text_secs:
            for i in range(len(words) - 4):
                w1, w2, w3, w4 = words[i], words[i+1], words[i+2], words[i+3]
                if (w1 & 0xFFFF0000) == 0x806D0000 and w2 == 0x4E800020 and (w3 & 0xFFFF0000) == 0x806D0000 and w4 == 0x4E800020:
                    mark('arena1lo', base + i*4)
                    mark('arena1hi', base + (i+2)*4)
                    break

    # Fallback 4: wpad
    if 'wpad_b' not in res:
        for base, words in text_secs:
            for i in range(len(words) - 3):
                w1, w2, w3 = words[i], words[i+1], words[i+2]
                if (w1 == 0x28030004 or w1 == 0x28030005) and ((w2 & 0xFFFF0000) == 0x41810000) and w3 == 0x1C630154:
                    bdown = base + i*4
                    mark('wpad_b', bdown)
                    mark('wpad_c', bdown + 40)
                    break

    if 'wpad_a' not in res and 'wpad_b' in res:
        bdown = res['wpad_b']
        for base, words in text_secs:
            if bdown > base and bdown < base + len(words)*4:
                bIdx = (bdown - base) // 4
                cur = bIdx - 1
                while cur > 0 and words[cur] != 0x4E800020: cur -= 1
                if cur > 0 and words[cur] == 0x4E800020:
                    scan = cur
                    while scan > 0 and (words[scan] & 0xFFFF0000) != 0x94210000: scan -= 1
                    if (words[scan] & 0xFFFF0000) == 0x94210000:
                        mark('wpad_a', base + scan*4)
                break

    # Fallback 5: lwp_heap_alloc (li r9, -10 -> 0x3920FFF6)
    if 'lwp_heap_alloc' not in res:
        for base, words in text_secs:
            for i in range(len(words)):
                if words[i] == 0x3920FFF6:
                    mark('lwp_heap_alloc', base + i*4)
                    break

    # Fallback 6: dsp_init (0x3D20DEAD, 0x6129BEEF)
    if 'dsp_init' not in res:
        for base, words in text_secs:
            for i in range(len(words) - 2):
                if words[i] == 0x3D20DEAD and words[i+1] == 0x6129BEEF:
                    scan = i
                    while scan > 0 and (words[scan] & 0xFFFF0000) != 0x94210000: scan -= 1
                    if (words[scan] & 0xFFFF0000) == 0x94210000:
                        mark('dsp_init', base + scan*4)
                        break

    # Fallback 7: memalign and _memalign_r via SYS_AllocateFramebuffer
    if 'memalign' not in res:
        for base, words in text_secs:
            for i in range(len(words) - 10):
                if words[i] == 0x1C8600D8: # mulli r4, r6, 216
                    for k in range(i, min(i+10, len(words))):
                        if words[k] == 0x38600020 and (words[k+1] & 0xFC000000) == 0x48000000:
                            branch = words[k+1]
                            rel = branch & 0x03FFFFFC
                            if rel & 0x02000000: rel -= 0x04000000
                            target = (base + (k+1)*4) + rel
                            mark('memalign', target)
                            break
                    if 'memalign' in res: break

    if 'memalign' in res and 'memalign_r' not in res:
        ma = res['memalign']
        for base, words in text_secs:
            if ma >= base and ma < base + len(words)*4:
                idx = (ma - base) // 4
                for k in range(idx, min(idx + 24, len(words))):
                    w = words[k]
                    if (w & 0xFC000001) == 0x48000000: # unconditional b (not bl)
                        rel = w & 0x03FFFFFC
                        if rel & 0x02000000: rel -= 0x04000000
                        target = (base + k*4) + rel
                        mark('memalign_r', target)
                        break

    # Fallback 8: console_write via devoptab "stdout"
    if 'console_write' not in res:
        s_idx = raw_data.find(b'stdout\0')
        if s_idx != -1:
            stdout_addr = None
            for d_base, d_off, d_sec in data_secs:
                if d_off <= s_idx < d_off + len(d_sec):
                    stdout_addr = d_base + (s_idx - d_off)
                    break
            if stdout_addr:
                s_bytes = struct.pack('>I', stdout_addr)
                ptr_idx = raw_data.find(s_bytes)
                while ptr_idx != -1:
                    w_r = struct.unpack('>I', raw_data[ptr_idx+16:ptr_idx+20])[0]
                    # check if w_r is code
                    for base, words in text_secs:
                        if base <= w_r < base + len(words)*4:
                            mark('console_write', w_r)
                            break
                    if 'console_write' in res: break
                    ptr_idx = raw_data.find(s_bytes, ptr_idx + 4)

    # Fallback 9: puts
    if 'puts' not in res:
        for base, words in text_secs:
            for i in range(len(words) - 12):
                if words[i] == 0x9421FFF0 and words[i+1] == 0x7C0802A6 and words[i+2] == 0x93E1000C and words[i+3] == 0x7C7F1B78 and \
                   words[i+6] == 0x80010014 and words[i+7] == 0x7FE4FB78 and words[i+8] == 0x83E1000C and words[i+9] == 0x38210010 and \
                   words[i+10] == 0x7C0803A6 and (words[i+11] & 0xFC000001) == 0x48000000:
                    mark('puts', base + i*4)
                    break

    return res, missing, ambiguous

for name, path in [('BetterPii', 'channel-test/betterpii/apps/betterpii/boot.dol'), ('Choices', 'boot(1).dol')]:
    res, missing, amb = run_resolver(path)
    print(f'=== {name} ===')
    print(f'Total resolved: {len(res)}')
    for k in ['video_setnextfb', 'video_waitvsync', 'arena1lo', 'arena1hi', 'memalign', 'memalign_r', 'lwp_heap_alloc', 'dsp_init', 'subsys_init', 'console_write', 'puts', 'printf', 'wpad_a', 'wpad_b']:
        print(f'  {k:16s} -> 0x{res.get(k, 0):08X}')
    print(f'Still missing: {missing}')
