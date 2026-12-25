import struct
d=open('cube.dol','rb').read()
text=d[256:256+0xd60]
data=d[3680:3680+0xc0]
try:
 import capstone
 print('capstone',capstone.__version__)
 md=capstone.Cs(capstone.CS_ARCH_PPC,capstone.CS_MODE_32|capstone.CS_MODE_BIG_ENDIAN)
 for ins in md.disasm(text,0x80004000):
  print(f'{ins.address:08x}: {ins.mnemonic:10s} {ins.op_str}')
except Exception as e:
 print('ERR',repr(e))
