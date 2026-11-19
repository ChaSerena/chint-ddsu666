#!/usr/bin/env python3
# One-shot DDSU666 clear test. Sends exactly one write command.
import os, struct, time, termios

PORT = '/dev/cu.usbserial-A50285BI'
ADDR = 3

def crc(data):
    c = 0xffff
    for b in data:
        c ^= b
        for _ in range(8):
            c = (c >> 1) ^ 0xa001 if c & 1 else c >> 1
    return c

def read_frame(reg, count):
    p = bytes([ADDR, 3, reg >> 8, reg & 255, count >> 8, count & 255])
    c = crc(p)
    return p + bytes([c & 255, c >> 8])

def write_clear_frame():
    p = bytes([ADDR, 0x10, 0, 2, 0, 1, 2, 0, 1])
    c = crc(p)
    return p + bytes([c & 255, c >> 8])

def valid(rx):
    return len(rx) >= 5 and crc(rx[:-2]) == ((rx[-1] << 8) | rx[-2])

def exchange(fd, tx, expected=None, timeout=0.9):
    os.write(fd, tx)
    end = time.monotonic() + timeout
    rx = b''
    while time.monotonic() < end:
        try:
            part = os.read(fd, 256)
        except BlockingIOError:
            part = b''
        if part:
            rx += part
            if expected and len(rx) >= expected:
                break
            if len(rx) >= 2 and rx[1] & 0x80 and len(rx) >= 5:
                break
        time.sleep(0.005)
    return rx

def read_word(fd, reg):
    rx = exchange(fd, read_frame(reg, 1), 7)
    if len(rx) != 7 or not valid(rx) or rx[:3] != bytes([ADDR, 3, 2]):
        raise RuntimeError('read failed: ' + rx.hex(' '))
    return int.from_bytes(rx[3:5], 'big')

def read_float(fd, reg):
    rx = exchange(fd, read_frame(reg, 2), 9)
    if len(rx) != 9 or not valid(rx) or rx[:3] != bytes([ADDR, 3, 4]):
        raise RuntimeError('read failed: ' + rx.hex(' '))
    return struct.unpack('>f', rx[3:7])[0]

fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
try:
    term = termios.tcgetattr(fd)
    print('port:', PORT, 'reported speed code:', term[4], '8N1 endpoint; no ioctl reconfiguration')
    before = read_float(fd, 0x4000)
    print('before import energy:', before, 'kWh')
    tx = write_clear_frame()
    print('clear TX (exactly once):', tx.hex(' '))
    rx = exchange(fd, tx, 8)
    print('clear RX:', rx.hex(' ') or '<timeout>')
    acknowledged = len(rx) == 8 and valid(rx) and rx[:6] == bytes([ADDR, 0x10, 0, 2, 0, 1])
    print('write acknowledgement:', acknowledged)
    time.sleep(0.5)
    after = read_float(fd, 0x4000)
    clear_value = read_word(fd, 0x0002)
    print('after import energy:', after, 'kWh')
    print('clear register readback:', clear_value)
    if not acknowledged:
        print('RESULT: ambiguous; command was not repeated')
    elif after <= before and after < 1.0:
        print('RESULT: clear acknowledged and energy appears reset; verify LCD')
    else:
        print('RESULT: command acknowledged; energy did not appear near zero, verify LCD/version')
finally:
    os.close(fd)
