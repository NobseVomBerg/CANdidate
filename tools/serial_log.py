"""Reset an ESP32 board over its USB serial port and print its log for some seconds.

Usage: python tools/serial_log.py <port> [seconds] [--ts]

--ts prefixes every line with the host time in seconds since the reset.

For checks without `idf.py monitor`, which needs an interactive terminal.
Needs pyserial: run it in the activated ESP-IDF environment, whose Python has it.
"""

import sys
import time

import serial


def main() -> int:
    port = sys.argv[1]
    ts = '--ts' in sys.argv
    nums = [a for a in sys.argv[2:] if a != '--ts']
    seconds = float(nums[0]) if nums else 8.0

    with serial.Serial(port, 115200, timeout=0.2) as ser:
        # Reset into the app: EN low through RTS, GPIO0 released through DTR.
        ser.dtr = False
        ser.rts = True
        time.sleep(0.1)
        ser.rts = False
        t0 = time.monotonic()
        pending = b''

        end = time.monotonic() + seconds
        while time.monotonic() < end:
            data = ser.read(4096)
            if data and ts:
                pending += data
                *lines, pending = pending.split(b'\n')
                for line in lines:
                    sys.stdout.buffer.write(b'[%7.3f] ' % (time.monotonic() - t0) + line + b'\n')
                sys.stdout.buffer.flush()
            elif data:
                # Raw bytes: the boot ROM prints non-UTF-8 bytes that a console codec may reject.
                sys.stdout.buffer.write(data)
                sys.stdout.buffer.flush()
    return 0


if __name__ == "__main__":
    sys.exit(main())
