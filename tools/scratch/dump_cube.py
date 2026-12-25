import struct
d=open('cube.dol','rb').read()
to=struct.unpack('>7I',d[:28]); do=struct.unpack('>11I',d[28:72])
ta=struct.unpack('>7I',d[72:100]); da=struct.unpack('>11I',d[100:144])
ts=struct.unpack('>7I',d[144:172]); ds=struct.unpack('>11I',d[172:216])
print('text offsets',to); print('text addrs',[hex(x) for x in ta]); print('text sizes',[hex(x) for x in ts])
print('data offsets',do); print('data addrs',[hex(x) for x in da]); print('data sizes',[hex(x) for x in ds])
print('entry',hex(struct.unpack('>I',d[224:228])[0]))
text=d[to[0]:to[0]+ts[0]]; data=d[do[0]:do[0]+ds[0]]
open('tools/scratch/cube_text.bin','wb').write(text)
open('tools/scratch/cube_data.bin','wb').write(data)
print('text bytes',len(text),'data bytes',len(data),'filesize',len(d))
