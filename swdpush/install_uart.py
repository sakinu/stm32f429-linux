#!/usr/bin/env python3
"""Install /root/bin/swdrecv on the board over the serial console, without taking the SD card out.

usage: swdpush/install_uart.py [SWDRECV]      (default swdpush/build/swdrecv, from `make swdrecv`)

Only needed once per SD card, and only when the card was not built with
`make rootfs-ext2` from this branch. It switches the board's console to raw
mode, has `busybox dd` read the file from it, checks the cksum, and renames it
into place. The bytes are paced at 2 ms each (the USART drops bytes otherwise),
so the 9 KB take about 20 s; swdpush.py does all other files over SWD.

Exit codes: 0 ok, 3 transfer or checksum failed, 5 console failed, 6 board busy.
"""
import os, re, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import swdpush as sp  # noqa: E402

DEST = "/root/bin/swdrecv"
PART = DEST + ".part"
PACE_S = 0.002


def send_raw(con, data):
    """Run `dd` on the board in raw mode and feed it DATA. True when dd finished."""
    s = con.s
    line = (f"busybox stty raw -echo; busybox dd of={PART} bs=1 count={len(data)} 2>/dev/null; "
            f"busybox stty sane; echo __IN\"\"STALLED__\r")
    s.lock()
    try:
        s.reset_input_buffer()
        s.write(line.encode())
        time.sleep(0.6 + len(line) * PACE_S)    # let the shell start dd and switch to raw
        for i in range(0, len(data), 256):
            c = data[i:i + 256]
            s.write(c)
            time.sleep(len(c) * PACE_S)
        out, end = b"", time.time() + 20
        while b"__INSTALLED__" not in out and time.time() < end:
            out += s.read(4096)
        end = time.time() + 2
        while not con.PROMPT.search(out) and time.time() < end:
            out += s.read(4096)
    finally:
        s.unlock()
    return b"__INSTALLED__" in out


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "build", "swdrecv")
    try:
        data = open(src, "rb").read()
        want = sp.host_cksum(src)
        sys.path.insert(0, os.path.join(sp.main_checkout(), "tools"))
        os.environ.setdefault("UART_CLIENT", "swdpush")
        import board
        lock = sp.flock(sp.BOARD_LOCK, "the board")  # noqa: F841 (held until exit)
        con = board.Console()
        sp.log(f"sending {src} ({len(data)} B) over the console, about {len(data) * PACE_S:.0f} s")
        if not send_raw(con, data):
            # dd may still be waiting for bytes; anything typed now would go into the file.
            raise sp.Fail(3, "dd did not finish: the console may be stuck in dd; check it before typing")
        out, rc = con.run(f"busybox chmod 755 {PART} && busybox cksum {PART}", timeout=20)
        m = re.search(r"^(\d+) (\d+) ", out, re.M)
        if rc or not m or (int(m[1]), int(m[2])) != want:
            con.run(f"busybox rm -f {PART}")
            raise sp.Fail(3, f"checksum mismatch: board {out.strip()[-120:]!r}, host {want[0]} {want[1]}")
        out, rc = con.run(f"busybox mv {PART} {DEST} && busybox sync")
        if rc:
            raise sp.Fail(3, f"rename failed: {out.strip()[-200:]}")
        sp.log(f"{DEST} installed, cksum {want[0]} ok")
        return 0
    except sp.Fail as e:
        sp.log(f"ERROR: {e}")
        return e.code
    except Exception as e:      # board.ConsoleError and friends
        sp.log(f"ERROR: {type(e).__name__}: {e}")
        return 5


if __name__ == "__main__":
    sys.exit(main())
