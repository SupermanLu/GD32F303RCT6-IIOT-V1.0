# -*- coding: utf-8 -*-
"""
GD32 网关 OTA 上传工具 (Modbus RTU 自定义功能码 0x41~0x44)

用法:
  python Tools/ota_upload.py --port COM11 --version 3
  python Tools/ota_upload.py --port COM11 --status-only
  python Tools/ota_upload.py --port COM11 --hex Output/iiot-gateway-f303.hex

协议(多字节小端):
  0x41 BEGIN : 41 | size u32 | crc32 u32 | version u32  -> 41 | status
  0x42 DATA  : 42 | offset u32 | dlen u8 | data         -> 42 | status
  0x43 END   : 43                                       -> 43 | status
  0x44 STATUS: 44 -> 44 | state u8 | received u32 | size u32 | version u32 | crc32 u32

流程: 读取 Keil hex 中 0x08008000 起的镜像 -> BEGIN -> 轮询 READY ->
      逐块 DATA(支持断点续传/重试) -> END -> 等待重启安装 -> 轮询 STATUS 确认版本
"""
import argparse
import os
import struct
import sys
import time
import zlib

import serial

SLOT_A = 0x08008000
CHUNK = 96
STATE_NAMES = {0: 'IDLE', 1: 'ERASING', 2: 'READY', 3: 'DONE', 4: 'FAILED'}
ERR_NAMES = {0: 'OK', 1: 'BUSY', 2: 'PARAM', 3: 'OFFSET', 4: 'FLASH', 5: 'META', 6: 'CRC'}

DEFAULT_HEX = os.path.normpath(os.path.join(
    os.path.dirname(os.path.abspath(__file__)), '..', 'Output', 'iiot-gateway-f303.hex'))


def crc16(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def build(slave, func, payload=b''):
    fr = bytes([slave, func]) + payload
    c = crc16(fr)
    return fr + bytes([c & 0xFF, c >> 8])


def parse(resp, slave, func):
    if len(resp) < 4:
        return None
    if resp[0] != slave or resp[1] != func:
        return None
    c = crc16(resp[:-2])
    if resp[-2] != (c & 0xFF) or resp[-1] != (c >> 8):
        return None
    return resp[2:-2]


def xfer(ser, frame, expect_len, timeout=0.4):
    ser.reset_input_buffer()
    ser.write(frame)
    ser.flush()
    buf = b''
    deadline = time.time() + timeout
    while time.time() < deadline and len(buf) < expect_len:
        n = ser.in_waiting
        if n:
            buf += ser.read(n)
            deadline = time.time() + 0.08
        else:
            time.sleep(0.002)
    return buf


def load_hex_image(path, base):
    mem = {}
    ext = 0
    with open(path, 'r', encoding='utf-8') as f:
        for line in f:
            line = line.strip()
            if not line.startswith(':'):
                continue
            raw = bytes.fromhex(line[1:])
            if len(raw) < 5:
                continue
            n = raw[0]
            addr = (raw[1] << 8) | raw[2]
            typ = raw[3]
            data = raw[4:4 + n]
            if (sum(raw) & 0xFF) != 0:
                raise ValueError('hex checksum error: ' + line)
            if typ == 0:
                full = (ext << 16) + addr
                for i, v in enumerate(data):
                    mem[full + i] = v
            elif typ == 1:
                break
            elif typ == 4:
                ext = (data[0] << 8) | data[1]
            elif typ == 2:
                ext = ((data[0] << 8) | data[1]) << 4
    if not mem:
        raise ValueError('empty hex')
    lo, hi = min(mem), max(mem)
    if lo != base:
        raise ValueError('hex starts at 0x%08X, expected 0x%08X' % (lo, base))
    img = bytearray([0xFF]) * (hi - lo + 1)
    for a, v in mem.items():
        img[a - lo] = v
    while len(img) % 4:
        img.append(0xFF)
    return bytes(img)


def query_status(ser, slave, timeout=0.6):
    r = xfer(ser, build(slave, 0x44), 21, timeout)
    body = parse(r, slave, 0x44)
    if body is None or len(body) != 17:
        return None
    state = body[0]
    received, total, version, crc = struct.unpack('<IIII', body[1:17])
    return {'state': state, 'received': received, 'total': total,
            'version': version, 'crc': crc}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', required=True)
    ap.add_argument('--baud', type=int, default=9600)
    ap.add_argument('--slave', type=int, default=1)
    ap.add_argument('--hex', default=DEFAULT_HEX)
    ap.add_argument('--version', type=int, default=2)
    ap.add_argument('--status-only', action='store_true')
    args = ap.parse_args()

    img = load_hex_image(args.hex, SLOT_A)
    crc = zlib.crc32(img) & 0xFFFFFFFF
    print('image: %d bytes (%.1f KB), crc32=0x%08X, version=%d'
          % (len(img), len(img) / 1024.0, crc, args.version))
    if len(img) > 0x18000:
        print('ERROR: image exceeds 96KB slot')
        return 1

    ser = serial.Serial(args.port, args.baud, timeout=0.05)
    time.sleep(0.8)

    st = query_status(ser, args.slave)
    print('status before:', st, STATE_NAMES.get(st['state']) if st else 'NO RESPONSE')
    if args.status_only:
        return 0

    if st is None:
        print('ERROR: no Modbus response, check port/baud/wiring')
        return 1
    if st['state'] in (1, 3):
        print('ERROR: device busy (state=%s)' % STATE_NAMES.get(st['state']))
        return 1
    if st['state'] == 2:
        print('NOTE: device in READY (previous attempt aborted), restart from BEGIN')

    # BEGIN
    r = xfer(ser, build(args.slave, 0x41, struct.pack('<III', len(img), crc, args.version)), 5)
    body = parse(r, args.slave, 0x41)
    if body is None:
        print('ERROR: BEGIN no response')
        return 1
    print('BEGIN status:', ERR_NAMES.get(body[0], body[0]))
    if body[0] != 0:
        return 1

    # 等待 Slot B 擦除完成
    t0 = time.time()
    while time.time() - t0 < 20:
        st = query_status(ser, args.slave)
        if st and st['state'] == 2:
            break
        if st and st['state'] == 4:
            print('ERROR: erase failed')
            return 1
        time.sleep(0.25)
    else:
        print('ERROR: timeout waiting READY')
        return 1
    print('READY after %.1fs, start transfer' % (time.time() - t0))

    # DATA (从已接收偏移续传)
    offset = st['received'] if st else 0
    t0 = time.time()
    while offset < len(img):
        chunk = img[offset:offset + CHUNK]
        payload = struct.pack('<I', offset) + bytes([len(chunk)]) + chunk
        ok = False
        for attempt in range(3):
            r = xfer(ser, build(args.slave, 0x42, payload), 5, 0.45)
            body = parse(r, args.slave, 0x42)
            if body is None:
                st = query_status(ser, args.slave)
                if st and st['received'] == offset + len(chunk):
                    ok = True
                    break
                continue
            if body[0] == 0:
                ok = True
                break
            if body[0] == 3:
                st = query_status(ser, args.slave)
                if st and st['received'] == offset + len(chunk):
                    ok = True
                    break
            print('  DATA offset=%d status=%s, retry %d' % (offset, ERR_NAMES.get(body[0], body[0]), attempt + 1))
            time.sleep(0.1)
        if not ok:
            print('ERROR: DATA failed at offset %d' % offset)
            return 1
        offset += len(chunk)
        if (offset // CHUNK) % 64 == 0 or offset == len(img):
            pct = 100.0 * offset / len(img)
            print('  %5.1f%%  %d/%d  %.0fs' % (pct, offset, len(img), time.time() - t0))

    print('all data sent in %.1fs, send END' % (time.time() - t0))

    # END
    r = xfer(ser, build(args.slave, 0x43), 5, 0.8)
    body = parse(r, args.slave, 0x43)
    if body is None:
        print('ERROR: END no response')
        return 1
    print('END status:', ERR_NAMES.get(body[0], body[0]))
    if body[0] != 0:
        return 1

    # 等待重启 + Bootloader 搬运 + 新 app 启动
    print('waiting reboot/install ...')
    t0 = time.time()
    st = None
    while time.time() - t0 < 30:
        time.sleep(0.5)
        st = query_status(ser, args.slave, 0.35)
        if st and st['state'] == 0 and st['version'] == args.version:
            print('PASS: installed version=%d in %.1fs' % (st['version'], time.time() - t0))
            return 0
    print('ERROR: timeout waiting new firmware (last status: %s)' % st)
    return 1


if __name__ == '__main__':
    sys.exit(main())
