import os, termios, time, fcntl, struct
PORT='/dev/cu.usbserial-A50285BI'
ADDR=3

def crc(data):
    c=0xffff
    for b in data:
        c ^= b
        for _ in range(8): c=(c>>1)^0xa001 if c&1 else c>>1
    return c

def frame(reg,count):
    p=bytes([ADDR,3,reg>>8,reg&255,count>>8,count&255])
    c=crc(p)
    return p+bytes([c&255,c>>8])

def dump(b): return ' '.join(f'{x:02X}' for x in b)

def setup(fd):
    # PTD02HW's macOS virtual serial endpoint rejects ioctl termios writes; it already reports 9600.
    print('termios left unchanged:',termios.tcgetattr(fd)[4:6])

def read_reply(fd,tx):
    os.write(fd,tx)
    end=time.monotonic()+0.8; buf=b''
    while time.monotonic()<end:
        try: x=os.read(fd,256)
        except BlockingIOError: x=b''
        if x:
            buf+=x
            if len(buf)>=3 and buf[1]==3 and len(buf)>=5+buf[2]: break
            if len(buf)>=5 and buf[1]&0x80: break
        time.sleep(.005)
    return buf

fd=os.open(PORT,os.O_RDWR|os.O_NOCTTY|os.O_NONBLOCK)
try:
    try: fcntl.ioctl(fd,termios.TIOCEXCL)
    except OSError: pass
    setup(fd)
    print('PORT',PORT,'9600 8N1 addr',ADDR)
    for reg,name in [(0x0000,'ucode'),(0x0001,'version'),(0x0002,'clear_register_read_only'),(0x0005,'protocol'),(0x0006,'address'),(0x000b,'meter_type'),(0x000c,'baud_code'),(0x2000,'voltage'),(0x2002,'current'),(0x2004,'power'),(0x2006,'reactive'),(0x200a,'pf'),(0x200e,'frequency'),(0x4000,'import_energy'),(0x400a,'export_energy')]:
        tx=frame(reg,1 if reg<0x1000 else 2)
        rx=read_reply(fd,tx)
        ok=len(rx)>=5 and rx[0]==ADDR and rx[1]==3 and crc(rx[:-2])==(rx[-1]<<8|rx[-2])
        print(name,'TX',dump(tx),'RX',dump(rx),'VALID',ok)
        if ok and rx[1]==3:
            data=rx[3:-2]
            if len(data)==2: print('  WORD',int.from_bytes(data,'big'))
            elif len(data)==4: print('  FLOAT_BE',struct.unpack('>f',data)[0],'FLOAT_WORD_SWAP',struct.unpack('>f',data[2:]+data[:2])[0])
        time.sleep(.1)
finally: os.close(fd)
