import struct
d=open('tools/scratch/cube_data.bin','rb').read()
for o in range(0,len(d),4):
    w=d[o:o+4]
    print(f'0x{0x80004d60+o:08x}  {w.hex()}  s={struct.unpack(">i",w)[0]:12d} f={struct.unpack(">f",w)[0]:.8g}')
