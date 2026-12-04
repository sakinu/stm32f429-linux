#!/usr/bin/env python3
"""Test swdpush.py and swdrecv.c on the host, without the board.

usage: swdpush/test_host.py

swdrecv.c is built for the host. Its RAM is written through /proc/PID/mem
instead of SWD, and the board's shell commands run in a local shell, with
/root mapped to a temporary directory. `busybox X` runs the host's busybox,
or coreutils' X when the host's busybox lacks that applet.
"""
import ctypes, os, re, shutil, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import swdpush as sp  # noqa: E402

PR_SET_CHILD_SUBREAPER = 36


class ProcMemTarget:
    """Memory of the local swdrecv. It is started by a shell with `&`, so it
    would be reparented to init; as a subreaper we stay its ancestor, which
    Yama's ptrace_scope=1 requires for /proc/PID/mem."""

    def __init__(self):
        self.pid = None
        self.corrupt = False

    def attach(self, pid):
        self.pid = pid

    def _mem(self, mode):
        return open(f"/proc/{self.pid}/mem", mode, buffering=0)

    def read_words(self, addr, n):
        with self._mem("rb") as f:
            f.seek(addr)
            b = f.read(4 * n)
        return [int.from_bytes(b[4 * i:4 * i + 4], "little") for i in range(n)]

    def write_word(self, addr, val):
        with self._mem("wb") as f:
            f.seek(addr)
            f.write(val.to_bytes(4, "little"))

    def write_block(self, addr, data):
        if self.corrupt and len(data) > 100:
            data = data[:100] + bytes([data[100] ^ 0xFF]) + data[101:]
        with self._mem("wb") as f:
            f.seek(addr)
            f.write(data)


class LocalConsole:
    """Runs the board's commands locally. /root -> root dir, swdrecv -> the host build."""

    def __init__(self, root, swdrecv, target):
        self.root, self.swdrecv, self.target = root, swdrecv, target
        bb = shutil.which("busybox")
        self.applets = set(subprocess.run([bb, "--list"], capture_output=True, text=True).stdout.split()) if bb else set()

    def run(self, cmd, timeout=10):
        cmd = cmd.replace("/root/bin/swdrecv", self.swdrecv).replace("/root/", self.root + "/")
        # Applets the host's busybox lacks run from coreutils (the board has them all).
        cmd = re.sub(r"busybox (\w+)", lambda m: m[0] if m[1] in self.applets else m[1], cmd)
        # Output to a file, not a pipe: a pipe would make us wait for the
        # background swdrecv too, like a console never does.
        with tempfile.TemporaryFile("w+") as f:
            p = subprocess.run(["sh", "-c", cmd], stdout=f, stderr=subprocess.STDOUT, timeout=timeout)
            f.seek(0)
            out = f.read()
        m = re.search(r"SWDRECV ctl=\S+ pid=(\d+)", out)
        if m:
            self.target.attach(int(m[1]))
        return out, p.returncode


def main():
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0):
        sys.exit("prctl(PR_SET_CHILD_SUBREAPER) failed")
    work = tempfile.mkdtemp(prefix="swdpush-test-")
    root = os.path.join(work, "root")
    os.makedirs(root)
    exe = os.path.join(work, "swdrecv")
    subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-o", exe, os.path.join(HERE, "swdrecv.c")],
                   check=True)

    target = ProcMemTarget()
    con = LocalConsole(root, exe, target)
    chunk = 32 * 1024
    fails = 0

    def case(name, size, gen="random", mode=0o755, expect_ok=True, corrupt=False, existing=None):
        nonlocal fails
        src = os.path.join(work, name)
        with open(src, "wb") as f:
            if gen == "random":
                f.write(os.urandom(size))
            else:                                   # compressible, like an ELF
                f.write((b"lvgl" * (size // 4 + 1))[:size])
        os.chmod(src, mode)
        dest = "/root/" + name
        local = os.path.join(root, name)
        if existing is not None:
            open(local, "wb").write(existing)
        target.corrupt = corrupt
        t = time.time()
        try:
            r = sp.push_file(con, target, src, dest, idle_s=5)
            ok = (open(local, "rb").read() == open(src, "rb").read()
                  and os.stat(local).st_mode & 0o777 == mode)
            detail = f"gz {r['gz']} B, {time.time() - t:.2f} s"
        except sp.Fail as e:
            ok, detail = False, str(e)
        leftovers = [f for f in os.listdir(root) if f.startswith(".swdpush") or f.endswith(".swdpush-new")]
        kept = existing is None or open(local, "rb").read() in (existing, open(src, "rb").read())
        good = ok == expect_ok and not leftovers and kept
        fails += not good
        print(f"{'ok  ' if good else 'FAIL'} {name:28s} {size:8d} B  {'pushed' if ok else 'refused'}"
              f"  ({detail}){'  leftovers ' + str(leftovers) if leftovers else ''}"
              f"{'' if kept else '  OLD FILE DAMAGED'}")

    case("empty", 0)
    case("one-byte", 1)
    case("exact-chunk", chunk, gen="random")        # random data: gzip is a bit larger than one chunk
    case("compressible-1mb", 1 << 20, gen="text", mode=0o644)
    case("random-3mb", 3 << 20)                     # about doom1.wad
    case("replaces-old", 5000, existing=b"old contents")
    case("corrupted-in-transit", 200000, expect_ok=False, corrupt=True, existing=b"keep me")

    # A host that dies mid-transfer: swdrecv must time out and remove its file.
    out, rc = con.run(f"/root/bin/swdrecv -t 1 {sp.GZ} & busybox sleep 1")
    pid = target.pid
    time.sleep(2.5)
    gone = not os.path.exists(f"/proc/{pid}") or open(f"/proc/{pid}/stat").read().split()[2] == "Z"
    try:
        os.waitpid(pid, os.WNOHANG)
    except ChildProcessError:
        pass
    left = os.path.exists(os.path.join(root, ".swdpush.gz"))
    good = gone and not left
    fails += not good
    print(f"{'ok  ' if good else 'FAIL'} {'host-dies':28s} swdrecv exited: {gone}, file removed: {not left}")

    shutil.rmtree(work)
    print(f"failures {fails}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
