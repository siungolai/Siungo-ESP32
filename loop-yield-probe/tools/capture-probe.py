"""Capture loop-yield-probe serial output for issue #41.

Opens COM6 at 115200, resets the board, captures until the harness prints
arm,DONE plus a short settle window, writes raw bytes to probe-output.txt.
"""
import serial
import sys
import time

PORT = "COM6"
BAUD = 115200
DURATION_S = 45  # 15 windows x 2s + arm transitions + settle


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "probe-output.txt"
    ser = serial.Serial(PORT, BAUD, timeout=0.2)
    ser.dtr = False
    ser.rts = False
    time.sleep(0.2)
    ser.reset_input_buffer()

    buf = []
    deadline = time.time() + DURATION_S
    done_seen_at = None
    while time.time() < deadline:
        w = ser.in_waiting
        if w:
            data = ser.read(w)
            buf.append(data)
            text = data.decode("utf-8", "replace")
            if "arm,DONE" in text:
                done_seen_at = time.time()
                deadline = min(deadline, done_seen_at + 3)
        else:
            time.sleep(0.02)

    raw = b"".join(buf)
    with open(out, "wb") as f:
        f.write(raw)
    ser.close()
    print(f"captured {len(raw)} bytes -> {out}")
    print(raw.decode("utf-8", "replace"))


if __name__ == "__main__":
    main()
