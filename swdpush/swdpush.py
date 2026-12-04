#!/usr/bin/env python3
"""Copy files to the board's SD card through the ST-Link, without taking the card out.

usage:
  swdpush/swdpush.py [options] SRC[:DEST] [SRC[:DEST] ...]

  DEST defaults to /root/<basename of SRC>. Example:
    swdpush/swdpush.py cellphone/build/bin/lvglsim
    swdpush/swdpush.py --no-reset doomgeneric/doomgeneric/doom1.wad:/root/doom1.wad

Steps (see docs/RemoteUpdate.md):
  1. take the board lock /tmp/stm32-board.lock
  2. reset the board through the ST-Link and wait for the shell   (--no-reset: skip)
  3. per file: start /root/bin/swdrecv on the board, write the file into its RAM
     buffers over SWD (it writes them next to DEST), check the cksum, then
     rename it over DEST. No compression: before musl patch 0025 busybox zcat called a broken setjmp, which
     hangs this board (docs/RemoteUpdate.md)
  4. reset again, so the next run starts from fresh memory       (--no-final-reset: skip)

Needs /root/bin/swdrecv on the SD card (swdpush/install_uart.py or make sdcard), and the local
tools/board.py and tools/uart.py of the main checkout (console and reset).

Exit codes: 0 ok, 2 usage, 3 transfer or checksum failed, 5 console/reset
failed, 6 board or ST-Link busy.
"""
import argparse, fcntl, os, re, shlex, socket, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

MAGIC, VERSION = 0x52445753, 1
# Word indices of swdrecv's ctl block. Keep in sync with swdrecv.c.
W_MAGIC, W_VERSION, W_PID, W_CHUNK, W_NSLOT, W_STATE, W_ERR, W_RECEIVED, W_TOTAL, W_EOF, W_SLOT0 = range(11)
S_SEQ, S_LEN, S_ADDR_LO, S_ADDR_HI = range(4)
ST_RECEIVING, ST_DONE, ST_ERROR = 1, 2, 3

BOARD_LOCK = "/tmp/stm32-board.lock"     # whole session: reset + transfer + reset
STLINK_LOCK = "/tmp/swoprof.lock"        # the ST-Link, shared with swoprof/screenshot/reset
TCL_PORT = 6666
START_S = 15                             # wait this long for swdrecv to print its ctl address


class Fail(Exception):
    def __init__(self, code, msg):
        super().__init__(msg)
        self.code = code


def log(msg):
    print(f"[swdpush] {msg}", flush=True)


def main_checkout():
    """Directory holding tools/ and buildroot: this checkout, or the main one
    when running from a git worktree (both are untracked)."""
    if os.path.isdir(os.path.join(ROOT, "tools")):
        return ROOT
    common = subprocess.run(["git", "-C", ROOT, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                            capture_output=True, text=True).stdout.strip()
    return os.path.dirname(common) if common else ROOT


def flock(path, what):
    f = open(path, "w")
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        f.close()
        raise Fail(6, f"{what} is busy ({path} is locked)")
    return f


# ---------------------------------------------------------------- target memory

class OpenOCDTarget:
    """Word and block access to the running board through OpenOCD's Tcl port."""

    def __init__(self, checkout):
        try:
            socket.create_connection(("127.0.0.1", TCL_PORT), timeout=0.5).close()
            raise Fail(6, f"another OpenOCD already listens on port {TCL_PORT}")
        except OSError:
            pass
        oocd = os.path.join(checkout, "buildroot-2026.02/output/host/bin/openocd")
        self.p = subprocess.Popen([oocd, "-f", "board/stm32f429disc1.cfg", "-c", "init"], cwd=checkout,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        end = time.time() + 15
        while True:
            try:
                self.s = socket.create_connection(("127.0.0.1", TCL_PORT), timeout=30)
                return
            except OSError:
                if self.p.poll() is not None or time.time() > end:
                    self.p.kill()
                    raise Fail(6, "OpenOCD could not attach (ST-Link in use, or board off?)")
                time.sleep(0.3)

    def _cmd(self, cmd):
        self.s.sendall(cmd.encode() + b"\x1a")
        buf = b""
        while not buf.endswith(b"\x1a"):
            chunk = self.s.recv(65536)
            if not chunk:
                raise Fail(3, "OpenOCD closed the connection")
            buf += chunk
        return buf[:-1].decode(errors="replace")

    def read_words(self, addr, n):
        vals = []
        for line in self._cmd(f"mdw 0x{addr:08x} {n}").splitlines():
            if ":" in line:
                vals += [int(v, 16) for v in line.split(":", 1)[1].split()]
        if len(vals) != n:
            raise Fail(3, f"read at 0x{addr:08x} failed")
        return vals

    def write_word(self, addr, val):
        out = self._cmd(f"mww 0x{addr:08x} 0x{val:08x}")
        if "rror" in out:
            raise Fail(3, f"write at 0x{addr:08x} failed: {out.strip()}")

    def write_block(self, addr, data):
        with tempfile.NamedTemporaryFile(suffix=".bin") as f:
            f.write(data)
            f.flush()
            out = self._cmd(f"load_image {f.name} 0x{addr:08x} bin")
        if "rror" in out or "downloaded" not in out:
            raise Fail(3, f"block write at 0x{addr:08x} failed: {out.strip()[-200:]}")

    def close(self):
        try:
            self.s.sendall(b"shutdown\x1a")
        except OSError:
            pass
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.p.kill()


# ---------------------------------------------------------------- one transfer

def parse_ctl(out):
    for line in out.splitlines():
        if line.startswith("SWDRECV ctl="):
            f = dict(kv.split("=") for kv in line.split()[1:])
            return int(f["ctl"], 16), int(f["pid"])
    raise Fail(3, f"swdrecv did not start within {START_S} s: {out.strip()[-200:]!r}")


def host_cksum(path):
    out = subprocess.run(["cksum", path], capture_output=True, text=True, check=True).stdout.split()
    return int(out[0]), int(out[1])


def push_file(con, target, src, dest, idle_s=30):
    """con: .run(cmd, timeout) -> (output, rc); target: memory access."""
    raw = open(src, "rb").read()
    mode = os.stat(src).st_mode & 0o777
    want = host_cksum(src)
    new = dest + ".swdpush-new"
    q = shlex.quote

    # swdrecv's output goes to a file: after a reset its first start is slow (cold
    # cache), and console output that arrives after the prompt is dropped.
    log_f = dest + ".swdpush-log"
    con.run(f"/root/bin/swdrecv -t {idle_s:g} {q(new)} > {q(log_f)} 2>&1 &", timeout=10)
    end = time.time() + START_S
    while True:
        out, rc = con.run(f"busybox sleep 0.5; busybox cat {q(log_f)}", timeout=10)
        if "SWDRECV" in out or time.time() > end:
            break
    con.run(f"busybox rm -f {q(log_f)}", timeout=10)
    ctl, pid = parse_ctl(out)
    w = lambda i: ctl + 4 * i                       # noqa: E731
    head = target.read_words(ctl, W_SLOT0 + 4 * 2)
    if head[W_MAGIC] != MAGIC or head[W_VERSION] != VERSION or head[W_PID] != pid:
        raise Fail(3, f"no swdrecv header at 0x{ctl:08x} (stale address?)")
    chunk, nslot = head[W_CHUNK], head[W_NSLOT]
    slots = target.read_words(w(W_SLOT0), 4 * nslot)
    addr = [slots[4 * i + S_ADDR_LO] | slots[4 * i + S_ADDR_HI] << 32 for i in range(nslot)]

    t0 = time.time()
    pieces = [raw[i:i + chunk] for i in range(0, len(raw), chunk)]
    for k, piece in enumerate(pieces, 1):
        i = (k - 1) % nslot
        seq = w(W_SLOT0 + 4 * i + S_SEQ)
        end = time.time() + idle_s
        while target.read_words(seq, 1)[0] != 0:     # board still writing this slot
            if time.time() > end:
                raise Fail(3, "swdrecv stopped taking data")
            time.sleep(0.002)
        target.write_block(addr[i], piece)
        target.write_word(w(W_SLOT0 + 4 * i + S_LEN), len(piece))
        target.write_word(seq, k)
    target.write_word(w(W_TOTAL), len(pieces))
    target.write_word(w(W_EOF), 1)
    end = time.time() + idle_s + 30                 # the last chunk and fsync
    while True:
        state, err, got = target.read_words(w(W_STATE), 3)
        if state in (ST_DONE, ST_ERROR):
            target.write_word(w(W_EOF), 2)          # read: swdrecv may exit now
        if state == ST_DONE:
            break
        if state == ST_ERROR or time.time() > end:
            raise Fail(3, f"swdrecv failed (state {state}, errno {err})")
        time.sleep(0.05)
    t_swd = time.time() - t0
    if got != len(raw):
        raise Fail(3, f"swdrecv wrote {got} of {len(raw)} bytes")

    out, rc = con.run(f"busybox chmod {mode:o} {q(new)} && busybox cksum {q(new)}", timeout=120)
    # Check the cksum line itself, not only the exit status.
    m = re.search(r"^(\d+) (\d+) ", out, re.M)
    got_ck = (int(m[1]), int(m[2])) if m else None
    if rc != 0 or got_ck != want:
        con.run(f"busybox rm -f {q(new)}", timeout=10)
        raise Fail(3, f"checksum mismatch for {dest}: board {out.strip()[-120:]!r}, host {want[0]} {want[1]}")
    out, rc = con.run(f"busybox mv {q(new)} {q(dest)} && busybox sync", timeout=60)
    if rc != 0:
        raise Fail(3, f"could not replace {dest}: {out.strip()[-200:]}")
    return {"bytes": len(raw), "swd_s": t_swd, "cksum": want[0]}


# ---------------------------------------------------------------- board session

class BoardConsole:
    def __init__(self, board):
        self.board = board
        self.c = None

    def connect(self, wait_s=0):
        end = time.time() + wait_s
        while True:
            try:
                self.c = self.board.Console()
                return
            except self.board.ConsoleError as e:
                if time.time() > end:
                    raise Fail(5, f"no board shell: {e}")
                time.sleep(2)

    def run(self, cmd, timeout=10):
        try:
            return self.c.run(cmd, timeout=timeout)
        except self.board.ConsoleError as e:
            raise Fail(5, str(e))

    def close(self):
        if self.c:
            self.c.close()
            self.c = None


def reset(uart):
    rc, msg = uart.hw_reset()
    if rc:
        raise Fail(6 if "busy" in msg else 5, f"reset failed: {msg}")


def parse_pairs(items):
    pairs = []
    for it in items:
        src, _, dest = it.partition(":")
        if not os.path.isfile(src):
            raise Fail(2, f"no such file: {src}")
        dest = dest or "/root/" + os.path.basename(src)
        if not dest.startswith("/root/"):
            raise Fail(2, f"{dest}: only files under /root (the SD card) can be pushed")
        pairs.append((src, dest))
    return pairs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("files", nargs="+", metavar="SRC[:DEST]")
    ap.add_argument("--no-reset", action="store_true", help="do not reset before the transfer")
    ap.add_argument("--no-final-reset", action="store_true", help="do not reset after the transfer")
    ap.add_argument("--dry-run", action="store_true", help="print the plan, touch nothing")
    a = ap.parse_args()
    try:
        pairs = parse_pairs(a.files)
        if a.dry_run:
            for src, dest in pairs:
                log(f"{src} ({os.path.getsize(src)} B) -> {dest}")
            log(f"reset before: {not a.no_reset}, after: {not a.no_final_reset}")
            return 0
        checkout = main_checkout()
        sys.path.insert(0, os.path.join(checkout, "tools"))
        os.environ.setdefault("UART_CLIENT", "swdpush")
        import board, uart  # noqa: E401

        lock = flock(BOARD_LOCK, "the board")
        con = BoardConsole(board)
        t_start = time.time()
        if not a.no_reset:
            log("reset")
            reset(uart)
            con.connect(wait_s=60)
        else:
            con.connect()
        out, rc = con.run("busybox ls /root/bin/swdrecv")
        if rc:
            raise Fail(5, "/root/bin/swdrecv is missing: install it once with swdpush/install_uart.py (docs/RemoteUpdate.md)")

        stlink = flock(STLINK_LOCK, "the ST-Link")
        target = OpenOCDTarget(checkout)
        try:
            for src, dest in pairs:
                r = push_file(con, target, src, dest)
                log(f"{dest}: {r['bytes']} B over SWD in {r['swd_s']:.1f} s "
                    f"= {r['bytes'] / 1024 / max(r['swd_s'], 1e-3):.0f} KiB/s, cksum {r['cksum']} ok")
        finally:
            target.close()
            stlink.close()
        con.close()
        if not a.no_final_reset:
            log("reset")
            reset(uart)
        log(f"done in {time.time() - t_start:.0f} s")
        lock.close()
        return 0
    except Fail as e:
        print(f"[swdpush] ERROR: {e}", file=sys.stderr)
        return e.code


if __name__ == "__main__":
    sys.exit(main())
