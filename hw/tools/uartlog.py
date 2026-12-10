"""Record a serial port to a file for N seconds (CRs stripped).
usage: python uartlog.py COMx 115200 SECONDS OUTFILE   (needs pyserial)"""
import sys, time, serial

port, baud, secs, out = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
t_try = time.time() + 60
while True:
    try:
        s = serial.Serial(port, baud, timeout=0.2)
        break
    except serial.SerialException:
        if time.time() > t_try:
            raise
        time.sleep(0.5)
t_end = time.time() + secs
n = 0
with open(out, 'wb') as f:
    while time.time() < t_end:
        b = s.read(4096)
        if b:
            b = b.replace(b'\r', b'')
            # drop UART noise (e.g. at reset): keep printable ASCII, \n, \t
            b = bytes(c for c in b if c in (9, 10) or 32 <= c < 127)
            f.write(b)
            f.flush()
            n += len(b)
s.close()
print('uartlog: %d bytes -> %s' % (n, out))
