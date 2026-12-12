from find_all_functions import parse_dol, disassemble_range

choices = parse_dol('boot(1).dol')
betterpi = parse_dol('channel-test/betterpii/apps/betterpii/boot.dol')

def search_ipc_ops(dol):
    # Search for references to IOS / IPC
    hits = []
    for s in dol['sections']:
        if not s['isText']: continue
        for i in range(len(s['data'])//4 - 10):
            # Check for mfmsr followed by mtmsr in a small function returning 0
            w1 = struct.unpack('>I', s['data'][i*4:i*4+4])[0]
            if w1 == 0x7D2000A6: # mfmsr r9
                w2 = struct.unpack('>I', s['data'][i*4+4:i*4+8])[0]
                if (w2 & 0xFC000000) == 0x54000000: # rlwinm
                    # check if nearby has bclr / blr
                    for k in range(2, 30):
                        if i+k >= len(s['data'])//4: break
                        wk = struct.unpack('>I', s['data'][(i+k)*4:(i+k)*4+4])[0]
                        if wk == 0x4E800020:
                            hits.append(s['addr'] + i*4)
                            break
    return hits

print("Choices mfmsr hits:", len(search_ipc_ops(choices)))
