import sys
import struct
import zlib

app_path = sys.argv[1]
meta_path = sys.argv[2]

app = open(app_path, "rb").read()

if len(app) == 0 or len(app) > 0xBC00:
    raise SystemExit("App size invalid")

crc = zlib.crc32(app) & 0xFFFFFFFF
meta = struct.pack("<IIII", 0x5A5A1234, len(app), crc, 1)

open(meta_path, "wb").write(meta)

print("AppLen =", len(app), hex(len(app)))
print("CRC32  =", hex(crc))