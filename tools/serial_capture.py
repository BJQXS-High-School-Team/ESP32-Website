"""Read a serial port for N seconds and write the raw bytes to a file.

Kept as a tool because the console code page mangles UTF-8 and PowerShell has no
reliable way to read a port without swallowing the output. Bytes go to disk; the
caller decodes them.

Two details that cost an empty capture the first time:
  - pyserial asserts DTR/RTS when the port is opened, and on an ESP devkit that
    holds EN low: the chip sits in reset and prints nothing. Both are released
    explicitly after open.
  - `--reset` pulses RTS, which is the EN line on the auto-reset circuit, so the
    capture starts at the boot banner instead of mid-run.
"""
import sys
import time

import serial

port = sys.argv[1]
seconds = float(sys.argv[2])
out_path = sys.argv[3]
baud = int(sys.argv[4]) if len(sys.argv) > 4 else 115200
do_reset = '--reset' in sys.argv[5:]

buf = bytearray()
deadline = time.time() + seconds
with serial.Serial(port, baud, timeout=0.2) as ser:
    ser.dtr = False
    ser.rts = False
    if do_reset:
        time.sleep(0.1)
        ser.rts = True     # EN low: hold in reset
        time.sleep(0.15)
        ser.rts = False    # release: boot
        time.sleep(0.05)
    while time.time() < deadline:
        chunk = ser.read(4096)
        if chunk:
            buf += chunk

with open(out_path, 'wb') as f:
    f.write(buf)
print('read %d bytes from %s' % (len(buf), port))
