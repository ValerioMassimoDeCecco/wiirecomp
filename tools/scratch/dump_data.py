import struct
d=open('tools/scratch/cube_data.bin','rb').read()
for off in range(0,len(d),4):
    b=d[off:off+4]
    u=struct.unpack('>I',b)[0]
    s=struct.unpack('>i',b)[0]
    f=struct.unpack('>f',b)[0]
    print(f'0x{0x80004d60+off:08x}: {b.hex()} u=0x{u:08x} s={s:12d} f={f:.7g}')
print('bytes 0x4d60..0x4dcc:')
for off in range(0,0x6c):
    print(f'{off:02x}: {d[off]:02x}', end='  ')
    if off%8==7: print()
