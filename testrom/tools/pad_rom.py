#!/usr/bin/env python3
"""pads a Mega Drive ROM to 256 KB, sets the header's ROM end and checksum"""
import sys
d=bytearray(open(sys.argv[1],'rb').read()); n=256*1024
while n<len(d): n*=2
d+=b'\xff'*(n-len(d)); d[0x1A4:0x1A8]=(n-1).to_bytes(4,'big'); s=sum(int.from_bytes(d[i:i+2],'big') for i in range(0x200,n,2))&0xFFFF; d[0x18E:0x190]=s.to_bytes(2,'big')
open(sys.argv[2],'wb').write(d); print(sys.argv[2],n//1024,'KB, checksum %04X'%s)
