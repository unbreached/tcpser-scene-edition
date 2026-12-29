#!/usr/bin/env python3
"""
tcpser regression tests. Standard library only.

    python3 tests/run_tests.py ./tcpser            # normal build
    make check                                     # same
    make check-asan                                # ASan+UBSan build, fails on any report

Each test starts its own tcpser in ip232 mode (-v = fake C64 side, -p = caller
side) on free loopback ports, drives both ends with sockets, and asserts on the
byte streams. The pty test needs a pty (macOS/Linux) and is skipped elsewhere.
"""
import base64
import http.client
import json
import os
from pathlib import Path
import re
import select
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

# Do not inherit a live console configuration or bind test modems to the LAN.
for key in list(os.environ):
    if key.startswith("TCPSER_"):
        del os.environ[key]
os.environ["TCPSER_LISTEN_BIND"] = "127.0.0.1"

BIN = sys.argv[1] if len(sys.argv) > 1 else "./tcpser"
VERBOSE = "-v" in sys.argv[2:]
SAN_RE = re.compile(rb"runtime error:|ERROR: (Address|Undefined|Thread)Sanitizer|SUMMARY: \w+Sanitizer")
RESULTS = []
LAST_TMP = ""


_given = set()
def free_port():
    # The kernel may hand back a port it has just given us (the socket is
    # closed before tcpser binds), so two calls in one test could collide.
    while True:
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        p = s.getsockname()[1]
        s.close()
        if p not in _given:
            _given.add(p)
            return p


def rd(sock, timeout=1.5, until=None):
    """Read until timeout (or until `until` bytes appear)."""
    sock.settimeout(0.1)
    out = b""
    end = time.time() + timeout
    while time.time() < end:
        try:
            d = sock.recv(4096)
            if not d:
                break
            out += d
            if until and until in out:
                break
        except socket.timeout:
            continue
        except OSError:
            break
    return out


def expect_closed(sock):
    # A timeout is a failure, even when no more payload arrived.
    sock.settimeout(3)
    try:
        while sock.recv(4096):
            pass
    except ConnectionResetError:
        pass


def web(port, path, method="GET", headers=None):
    con = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
    try:
        con.request(method, path, headers=headers or {})
        r = con.getresponse()
        return r.status, r.headers, r.read()
    finally:
        con.close()


def wait_port(port, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=0.3)
            s.close()
            return True
        except OSError:
            time.sleep(0.05)
    return False


class Server:
    def __init__(self, *extra, env=None, serial=None, config=None, vport=None, cport=None):
        self.vport = vport or free_port()
        self.cport = cport or free_port()
        self.tmp = tempfile.mkdtemp(prefix="tcpser-test-")
        self.log = os.path.join(self.tmp, "server.log")
        e = dict(os.environ)
        e["TCPSER_BLOCKLIST"] = os.path.join(self.tmp, "blocklist")
        e["TCPSER_ALLOWLIST"] = os.path.join(self.tmp, "allowlist")
        e.setdefault("ASAN_OPTIONS", "halt_on_error=0:detect_leaks=0")
        if env:
            e.update(env)
        if config:
            self.cmd = [BIN, "--config", config, "-l", "7", "-L", self.log] + list(extra)
        else:
            dev = ["-d", serial] if serial else ["-v", str(self.vport)]
            self.cmd = [BIN] + dev + ["-p", str(self.cport), "-l", "7", "-L", self.log] + list(extra)
        global LAST_TMP
        LAST_TMP = self.tmp
        self.errf = open(os.path.join(self.tmp, "stderr"), "wb")
        self.p = subprocess.Popen(self.cmd, stdout=self.errf, stderr=self.errf, env=e)
        # Readiness comes from the server's own log line: a probe connection
        # would occupy the single ip232 slot or place a real call.
        ok = False
        end = time.time() + 6
        while time.time() < end:
            if b"listening for connections" in self.logtext() or self.p.poll() is not None:
                ok = self.p.poll() is None
                break
            time.sleep(0.05)
        time.sleep(0.3)
        if not ok:
            raise RuntimeError("tcpser did not start: " + " ".join(self.cmd) + "\n" + self.stderr().decode(errors="replace"))

    def vice(self):
        s = socket.create_connection(("127.0.0.1", self.vport))
        time.sleep(0.2)
        return s

    def caller(self):
        s = socket.create_connection(("127.0.0.1", self.cport))
        time.sleep(0.2)
        return s

    def stderr(self):
        if not self.errf.closed:
            self.errf.flush()
        with open(self.errf.name, "rb") as f:
            return f.read()

    def logtext(self):
        try:
            with open(self.log, "rb") as f:
                return f.read()
        except OSError:
            return b""

    def alive(self):
        return self.p.poll() is None

    def stop(self, expect_carrier_loss=None):
        timed_out = False
        received = b""
        if self.p.poll() is None:
            self.p.terminate()
            # Measure the modem's response independently of process teardown.
            # TSan can defer SIGTERM until select wakes, then spend several
            # seconds finishing its reports after main has returned.
            if expect_carrier_loss is not None:
                received = rd(expect_carrier_loss, 3.5, until=b"NO CARRIER")
            try:
                self.p.wait(10 if "TSAN_OPTIONS" in os.environ or "tsan" in BIN else 5)
            except subprocess.TimeoutExpired:
                timed_out = True
                self.p.kill()
                self.p.wait()
        self.errf.close()
        err = self.stderr()
        if SAN_RE.search(err) or SAN_RE.search(self.logtext()):
            raise AssertionError("sanitizer report:\n" + err.decode(errors="replace")[-3000:])
        assert not timed_out, "tcpser did not exit after SIGTERM"
        if expect_carrier_loss is not None:
            assert b"NO CARRIER" in received, f"missing NO CARRIER on shutdown: {received!r}"
        return self.p.returncode


def test(name):
    def deco(fn):
        def run():
            t0 = time.time()
            try:
                fn()
                RESULTS.append((name, True, "", time.time() - t0))
                print(f"  ok    {name}  ({time.time()-t0:.1f}s)")
            except Exception as e:  # noqa
                RESULTS.append((name, False, str(e), time.time() - t0))
                print(f"  FAIL  {name}: {e}")
                print(f"        (server log/stderr in {LAST_TMP})")
        run.__name__ = fn.__name__
        run.__doc__ = name
        TESTS.append(run)
        return fn
    return deco


TESTS = []


# ---------------------------------------------------------------------------
@test("modem session: ATZ, RING, ATA, data both ways, +++, ATH0")
def t_session():
    srv = Server("-I")
    try:
        v = srv.vice()
        v.sendall(b"ATZ\r")
        r = rd(v, until=b"OK")
        assert b"OK" in r, f"ATZ got {r!r}"
        c = srv.caller()
        r = rd(v, 3.0, until=b"RING")
        assert b"RING" in r, f"no RING on C64 side: {r!r}"
        v.sendall(b"ATA\r")
        r = rd(v, 3.0, until=b"CONNECT")
        assert b"CONNECT" in r, f"no CONNECT: {r!r}"
        rd(c, 0.5)
        for i in range(3):
            c.sendall(b"hello from caller %d\r\n" % i)
            v.sendall(b"hello from bbs %d\r\n" % i)
        got_v = rd(v, 1.0)
        got_c = rd(c, 1.0)
        assert b"hello from caller 2" in got_v, f"C64 side got {got_v!r}"
        assert b"hello from bbs 2" in got_c, f"caller got {got_c!r}"
        time.sleep(1.2)
        v.sendall(b"+++")
        time.sleep(1.3)
        r = rd(v, 1.0, until=b"OK")
        assert b"OK" in r, f"escape got {r!r}"
        v.sendall(b"ATH0\r")
        r = rd(v, 2.0, until=b"OK")
        r += rd(v, 0.8)
        # Hayes: ATH from online command mode answers one OK and nothing else
        assert r.count(b"OK") == 1 and b"NO CARRIER" not in r, f"ATH0 got {r!r}"
        expect_closed(c)
        v.close(); c.close()
        assert srv.alive()
    finally:
        srv.stop()


@test("backspace gate (-x): two BACKSPACEs ring the modem, nothing before")
def t_bs_gate():
    srv = Server("-x", "-I")
    try:
        v = srv.vice()
        c = srv.caller()
        early = rd(v, 1.0)
        assert b"RING" not in early, "RING before the gate was passed"
        c.sendall(b"\x14\x14")
        r = rd(v, 3.0, until=b"RING")
        assert b"RING" in r, f"no RING after BACKSPACE x2: {r!r}"
        v.close(); c.close()
    finally:
        srv.stop()


@test("screen files (-P, -G): the caller gets the file bytes and nothing after them (no line end that scrolls a picture)")
def t_screen_files():
    d = tempfile.mkdtemp()
    pre = os.path.join(d, "pre.seq"); ok = os.path.join(d, "ok.seq")
    PRE = b"\x93" + b"\xa6" * 999          # a full 40x25 screen less one cell
    OK = b"\x1e" + b"\xa0" * 999
    open(pre, "wb").write(PRE); open(ok, "wb").write(OK)
    srv = Server("-x", "-I", "-P", pre, "-G", ok)
    try:
        v = srv.vice()
        c = srv.caller()
        got = rd(c, 1.5)
        assert got == PRE, f"banner: {len(got)} bytes, tail {got[-6:]!r}"
        c.sendall(b"\x14\x14")
        got = rd(c, 2.0)
        assert got == b"\x93" + OK, f"granted screen: {len(got)} bytes, tail {got[-6:]!r}"
        v.close(); c.close()
    finally:
        srv.stop()
        shutil.rmtree(d, ignore_errors=True)


@test("password gate (-k): wrong guesses drop, -F failures block the IP, right password rings")
def t_pw_gate():
    srv = Server("-k", "secret", "-F", "2", "-W", "5", "-I")
    try:
        blocks = Path(srv.tmp, "blocklist")
        blocks.write_text("# existing entries\n192.0.2.1")
        v = srv.vice()
        # two failed connections; tcpser also rate-limits one IP to one attempt per
        # 5 s, so space them out or the second one is dropped BEFORE the gate and
        # does not count as a gate failure.
        for _ in range(2):
            c = srv.caller()
            rd(c, 0.5)
            for _g in range(6):
                try:
                    c.sendall(b"wrong\r")     # tcpser drops the socket at its per-connection guess cap
                except OSError:
                    break
                time.sleep(0.15)
            rd(c, 1.0)
            c.close()
            time.sleep(5.5)
        assert b"RING" not in rd(v, 0.5), "RING without a correct password"
        assert b"Pre-connect gate failed" in srv.logtext(), "gate failures were not registered"
        assert blocks.read_text() == "# existing entries\n192.0.2.1\n127.0.0.1\n"
        # third connection: should be blocked (closed without a prompt)
        c = srv.caller()
        r = rd(c, 1.5)
        c.close()
        blocked = (b"Blocked IP" in srv.logtext()) or (r == b"")
        assert blocked, f"expected block after -F failures, got {r!r}"
        v.close()
    finally:
        srv.stop()
    # fresh server: correct password passes
    time.sleep(0.5)
    srv = Server("-k", "secret", "-I")
    try:
        v = srv.vice()
        c = srv.caller()
        rd(c, 0.5)
        c.sendall(b"secret\r")
        r = rd(v, 3.0, until=b"RING")
        assert b"RING" in r, f"no RING after correct password: {r!r}"
        v.close(); c.close()
    finally:
        srv.stop()


@test("web dashboard: token auth, status JSON, metrics, bad request, no CORS wildcard")
def t_web():
    wport = free_port()
    srv = Server("-H", str(wport), env={"TCPSER_DASH_TOKEN": "tok123", "TCPSER_DASH_TRAFFIC": "1"})
    try:
        assert wait_port(wport), "web port not listening"

        def http(path):
            s = socket.create_connection(("127.0.0.1", wport))
            s.sendall(b"GET " + path.encode() + b" HTTP/1.1\r\nHost: x\r\n\r\n")
            r = rd(s, 2.0)
            s.close()
            return r
        def http_raw(req):
            s = socket.create_connection(("127.0.0.1", wport))
            s.sendall(req)
            r = rd(s, 2.0)
            s.close()
            return r
        r = http("/api/status")
        assert r.startswith(b"HTTP/1.1 401"), r[:60]
        r = http("/api/status?token=tok123")
        assert r.startswith(b"HTTP/1.1 200") and b'"stats"' in r and b'"lines"' in r and b'"blocklist"' in r, r[:300]
        assert b"Access-Control-Allow-Origin" not in r, "CORS wildcard present"
        r = http("/metrics?token=tok123")
        assert b"tcpser_line_connected" in r, r[:200]
        # static page is served without auth (no data in it) and sign-in sets a cookie
        r = http("/")
        assert r.startswith(b"HTTP/1.1 200") and b"<html" in r.lower() and b"app.js" in r, r[:200]
        r = http("/app.js")
        assert r.startswith(b"HTTP/1.1 200") and b"javascript" in r.split(b"\r\n\r\n")[0], r[:200]
        r = http("/?token=tok123")
        assert r.startswith(b"HTTP/1.1 302") and b"Set-Cookie: tcpser_dash=" in r and b"HttpOnly" in r, r[:300]
        cookie = r.split(b"Set-Cookie: ", 1)[1].split(b";", 1)[0]
        assert b"tok123" not in cookie
        r = http("/?token=wrong")
        assert r.startswith(b"HTTP/1.1 401"), r[:60]
        r = http_raw(b"GET /api/status HTTP/1.1\r\nHost: x\r\nCookie: a=b; " + cookie + b"\r\n\r\n")
        assert r.startswith(b"HTTP/1.1 200"), "cookie auth failed: " + repr(r[:80])
        # actions: POST needs auth + the X-Requested-With header
        r = http_raw(b"POST /api/unblock HTTP/1.1\r\nHost: x\r\nCookie: " + cookie + b"\r\n\r\n")
        assert r.startswith(b"HTTP/1.1 403"), r[:60]
        r = http_raw(b"POST /api/unblock HTTP/1.1\r\nHost: x\r\nCookie: " + cookie + b"\r\nX-Requested-With: tcpser\r\n\r\n")
        assert r.startswith(b"HTTP/1.1 200") and b'"ok":true' in r, r[:120]
        r = http_raw(b"POST /api/line/7/hangup HTTP/1.1\r\nHost: x\r\nCookie: " + cookie + b"\r\nX-Requested-With: tcpser\r\n\r\n")
        assert r.startswith(b"HTTP/1.1 404"), r[:60]
        s = socket.create_connection(("127.0.0.1", wport))
        s.sendall(b"GARBAGE\r\n\r\n")
        r = rd(s, 2.0); s.close()
        assert b"400" in r[:20], r[:60]
    finally:
        srv.stop()


@test("CLI validation: bad options exit 2 with a message, -h exits 0 on stdout")
def t_cli():
    def run(*args):
        p = subprocess.run([BIN] + list(args), capture_output=True, timeout=10)
        return p.returncode, p.stdout, p.stderr
    for args in (["-v", "1", "-k", ""], ["-v", "1", "-s", "abc"], ["-v", "1", "-s", "12345"],
                 ["-v", "1", "-H", "99999"], ["-v", "1", "-P", "/nonexistent/x.seq"],
                 ["-v", "1", "-e", "notaurl"], ["-v", "1", "-n", "bad"], ["-v", "1", "-t", "Q"],
                 ["-Q"], ["-p", "6400"]):
        rc, out, err = run(*args)
        assert rc == 2, f"{args}: rc={rc} err={err[:120]!r}"
        assert b"tcpser:" in err, f"{args}: no message: {err[:120]!r}"
    rc, out, err = run("-h")
    assert rc == 0 and b"Usage" in out, f"-h rc={rc}"
    rc, out, err = run("-V")
    assert rc == 0 and b"TCPSER" in out


@test("config file: check validates and prints, errors carry line numbers, --config runs a session")
def t_config():
    def run(*args):
        p = subprocess.run([BIN] + list(args), capture_output=True, timeout=10)
        return p.returncode, p.stdout, p.stderr
    tmp = tempfile.mkdtemp(prefix="tcpser-cfg-")
    vport, cport = free_port(), free_port()
    conf = os.path.join(tmp, "t.conf")
    with open(conf, "w") as f:
        f.write(f"""# test
listen = {cport}
blocklist = {tmp}/bl
web-bind = 127.0.0.1
name = "Test BBS"

[line]
ip232 = {vport}
speed = 2400
init = &C0
backspace_gate = yes      # underscores and trailing comments are fine
gate-timeout = 30
""")
    # check: valid, prints the resolved config, creates nothing, exits 0
    rc, out, err = run("check", "--config", conf, "--log-file", os.path.join(tmp, "x.log"))
    assert rc == 0, f"check rc={rc}: {err[:300]!r}"
    assert b"configuration is valid" in out and b"BACKSPACE x2 (30s" in out and b"AT&C0" in out, out[:600]
    assert not os.path.exists(os.path.join(tmp, "x.log")), "check created the log file"
    # command line overrides the file
    rc, out, err = run("check", "--config", conf, "-W", "45")
    assert rc == 0 and b"(45s" in out, out[:400]
    # errors: unknown key, global key inside [line], [line] without device, bad flag value
    for body, needle in ((b"bogus = 1\n", b":1: unknown key 'bogus'"),
                         (b"[line]\nip232 = 1\nlisten = 2\n", b":3: 'listen' is a global"),
                         (b"[line]\nspeed = 2400\n", b"no 'device' or 'ip232'"),
                         (b"monitor = maybe\n[line]\nip232 = 1\n", b"flag expects yes/no")):
        bad = os.path.join(tmp, "bad.conf")
        with open(bad, "wb") as f:
            f.write(body)
        rc, out, err = run("check", "--config", bad)
        assert rc == 2 and needle in err, f"{body!r}: rc={rc} err={err[:200]!r}"
    # a flag set to "no" switches off what the line inherits from the one before
    two = os.path.join(tmp, "two.conf")
    with open(two, "w") as f:
        f.write(f"[line]\nip232 = {vport}\nbackspace-gate = yes\n[line]\nip232 = {free_port()}\nbackspace-gate = no\n")
    rc, out, err = run("check", "--config", two)
    lines = [l for l in out.splitlines() if b"baud" in l]
    assert rc == 0 and len(lines) == 2 and b"BACKSPACE x2" in lines[0] and b"no gate" in lines[1], out[:600]
    # more lines than tcpser has: an error, not a silent drop of every later option
    many = []
    for k in range(17):
        many += ["-v", str(20000 + k)]
    rc, out, err = run(*(["check"] + many + ["-p", str(cport), "-x"]))
    assert rc == 2 and b"too many lines" in err, f"17 lines: rc={rc} {err[:200]!r}"
    rc, out, err = run("check", "--config", os.path.join(tmp, "missing.conf"))
    assert rc == 2 and b"No such file" in err, err[:200]
    # long options on the command line
    rc, out, err = run("check", "--ip232", str(vport), "--listen", str(cport), "--speed", "1200", "--backspace-gate", "--web", "1", "--web-token", "bad token")
    assert rc == 2 and b"TCPSER_DASH_TOKEN" in err, f"token validation: rc={rc} {err[:200]!r}"
    rc, out, err = run("check", "--ip232", str(vport), "--listen", str(cport), "--speed", "1200", "--backspace-gate")
    assert rc == 0 and b"@ 1200 baud, BACKSPACE x2" in out, out[:400]
    # and a real session started from the file (gate from the file applies)
    srv = Server(config=conf, vport=vport, cport=cport)
    try:
        v = srv.vice()
        c = srv.caller()
        r = rd(c, 1.5)
        assert r, "no gate prompt from the file-configured line"
        c.sendall(b"\x14\x14")
        r = rd(v, 3.0, until=b"RING")
        assert b"RING" in r, f"no RING after BACKSPACE x2: {r!r}"
        c.close(); v.close()
    finally:
        srv.stop()


@test("webhook (-e): GATE_FAIL is POSTed as JSON by the spawned curl; SIGUSR1 dumps real counters")
def t_webhook():
    import http.server, threading, shutil, signal as _signal
    if not shutil.which("curl"):
        print("        (curl not installed, webhook delivery not exercised)")
    hits = []
    class H(http.server.BaseHTTPRequestHandler):
        def do_POST(self):
            n = int(self.headers.get("Content-Length", "0"))
            hits.append((self.path, self.headers.get("Content-Type", ""), self.rfile.read(n)))
            self.send_response(204); self.end_headers()
        def log_message(self, *a): pass
    httpd = http.server.HTTPServer(("127.0.0.1", 0), H)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{httpd.server_address[1]}/hook"
    srv = Server("-k", "secret", "-F", "5", "-W", "5", "-e", url)
    try:
        v = srv.vice()
        c = srv.caller()
        rd(c, 0.5)
        c.sendall(b"wrong\r")
        rd(c, 1.0)
        c.close()
        end = time.time() + 6
        while time.time() < end and not hits:
            time.sleep(0.1)
        if shutil.which("curl"):
            assert hits, "no webhook POST received within 6 s"
            path, ctype, body = hits[0]
            assert path == "/hook" and "application/json" in ctype, (path, ctype)
            assert b"GATE_FAIL" in body and b"127.0.0.1" in body, body[:200]
        # SIGUSR1: the stats dump must reflect the gate failure, not zeros
        srv.p.send_signal(_signal.SIGUSR1)
        # sanitizer builds deliver the signal at the next select() wake-up (2 s), so poll
        end = time.time() + 6
        err = b""
        while time.time() < end and b"Gate failed:" not in err:
            time.sleep(0.2)
            err = srv.stderr()
        assert b"Gate failed:  1" in err, err[-600:]
        v.close()
    finally:
        srv.stop()
        httpd.shutdown()


@test("AT parser: huge S-register number saturates, no crash; S value clamps to 255")
def t_at_overflow():
    srv = Server()
    try:
        v = srv.vice()
        v.sendall(b"ATS2=99999999999999999999\rATS2?\rATS7=50\rATS7?\r")
        r = rd(v, 2.0)
        assert b"255" in r and b"050" in r, r
        assert srv.alive()
    finally:
        srv.stop()


@test("serial port loss (pty): process survives, reconnect attempted, no accept spin")
def t_pty_loss():
    try:
        import pty
        m, s = pty.openpty()
    except Exception as e:  # noqa
        print("  skip  (no pty: %s)" % e)
        return
    slave = os.ttyname(s)
    srv = Server("-i", "S0=1", serial=slave)
    try:
        time.sleep(1.0)
        assert srv.alive(), "died on pty start (ENOTTY path)"
        c = srv.caller()
        ring = b""
        end = time.time() + 4
        while time.time() < end and b"CONNECT" not in ring:
            r, _, _ = select.select([m], [], [], 0.1)
            if r:
                ring += os.read(m, 4096)
        assert b"RING" in ring and b"CONNECT" in ring, f"pty saw {ring!r}"
        payload = bytes((i % 26) + 65 for i in range(20000))
        c.sendall(payload)
        time.sleep(2.0)  # C64 side stalled: tty queue fills
        got = b""
        end = time.time() + 8
        while time.time() < end and len(got) < 20000:
            r, _, _ = select.select([m], [], [], 0.1)
            if r:
                got += os.read(m, 65536)
        assert len(got) >= 19000, f"backpressure lost data: {len(got)}/20000"
        c.close()
        os.close(m)
        time.sleep(3.0)
        assert srv.alive(), "process died when the port vanished"
        lt = srv.logtext()
        assert b"lost" in lt.lower(), "no port-loss handling in log"
        assert lt.count(b"Could not accept") < 50, "accept loop spinning"
    finally:
        srv.stop()


def strip232(b):
    """Remove ip232 control codes (FF 00 / FF 01) and un-double FF FF."""
    out = bytearray(); i = 0
    while i < len(b):
        if b[i] == 0xff and i + 1 < len(b):
            if b[i + 1] == 0xff:
                out.append(0xff)
            i += 2
            continue
        out.append(b[i]); i += 1
    return bytes(out)


@test("outgoing calls: failed ATD leaves the line usable, CONNECT works, S7 timeout, ATD during RING is BUSY")
def t_dial():
    srv = Server()
    lst = socket.socket(); lst.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    lst.bind(("127.0.0.1", 0)); lst.listen(1)
    lport = lst.getsockname()[1]
    dead = free_port()
    try:
        v = srv.vice()
        v.sendall(b"ATE0\r"); rd(v, 1.0, until=b"OK")
        # 1. refused: a result code, then the line is on-hook in command mode
        v.sendall(b"ATDT127.0.0.1:%d\r" % dead)
        r = strip232(rd(v, 4.0, until=b"\r\n", ) + rd(v, 1.0))
        assert b"BUSY" in r or b"NO CARRIER" in r, f"refused dial got {r!r}"
        v.sendall(b"ATI0\r")
        r = strip232(rd(v, 2.0, until=b"OK"))
        assert b"TCPSER" in r, f"command after a failed dial was swallowed: {r!r}"
        c = srv.caller()
        r = strip232(rd(v, 3.0, until=b"RING"))
        assert b"RING" in r, f"caller after a failed dial did not ring (line stuck busy?): {r!r}"
        # 2. ATD while that call is ringing: BUSY, the caller is not dropped
        v.sendall(b"ATDT127.0.0.1:%d\r" % lport)
        r = strip232(rd(v, 2.0, until=b"BUSY"))
        assert b"BUSY" in r, f"ATD during RING got {r!r}"
        v.sendall(b"ATA\r")
        r = strip232(rd(v, 3.0, until=b"CONNECT"))
        assert b"CONNECT" in r, f"ringing caller was lost by the ATD: {r!r}"
        rd(c, 0.5); c.sendall(b"still here\r"); r = strip232(rd(v, 1.5, until=b"still here"))
        assert b"still here" in r, r
        c.close()
        r = strip232(rd(v, 3.0, until=b"NO CARRIER"))
        assert b"NO CARRIER" in r, r
        time.sleep(0.5); rd(v, 0.3)
        # 3. a call that connects; host name beginning with L is not "redial"
        v.sendall(b"ATDlocalhost:%d\r" % lport)
        lst.settimeout(5); rem, _ = lst.accept()
        r = strip232(rd(v, 3.0, until=b"CONNECT"))
        assert b"CONNECT" in r, f"dial got {r!r}"
        rem.sendall(b"from remote\r"); v.sendall(b"from c64\r")
        assert b"from remote" in strip232(rd(v, 1.5, until=b"remote"))
        assert b"from c64" in rd(rem, 1.5, until=b"c64")
        rem.close()
        r = strip232(rd(v, 3.0, until=b"NO CARRIER"))
        assert r.count(b"NO CARRIER") == 1 and b"OK" not in r, f"remote hangup got {r!r}"
        time.sleep(0.5); rd(v, 0.3)
        # 4. nobody answers: S7 bounds the wait and the line stays responsive
        blk = socket.socket(); blk.bind(("127.0.0.1", 0)); blk.listen(0)
        fill = []
        for _ in range(8):      # fill the accept queue so further SYNs hang
            f = socket.socket(); f.setblocking(False)
            try: f.connect(blk.getsockname())
            except OSError: pass
            fill.append(f)
        v.sendall(b"ATS7=2DT127.0.0.1:%d\r" % blk.getsockname()[1])
        t0 = time.time()
        r = strip232(rd(v, 8.0, until=b"\r\n") + rd(v, 0.5))
        took = time.time() - t0
        assert took < 7 and (b"NO ANSWER" in r or b"NO CARRIER" in r or b"CONNECT" in r), f"S7 dial took {took:.1f}s, got {r!r}"
        for f in fill: f.close()
        blk.close()
        assert srv.alive()
    finally:
        lst.close()
        srv.stop()


@test("telnet: negotiation survives the gate, split IAC, BINARY before the first AT, raw callers keep 0xFF")
def t_telnet():
    IAC, WILL, WONT, DO, DONT = 255, 251, 252, 253, 254
    srv = Server("-x", "-i", "S0=1")
    try:
        v = srv.vice()          # note: no AT typed, parity is still "unknown"
        c = srv.caller()
        rd(c, 0.8)
        c.sendall(bytes([IAC, DO, 3, IAC, WILL, 0]))     # a telnet client opens with negotiation
        time.sleep(0.3)
        c.sendall(b"\x08\x08")
        r = rd(c, 2.0)
        assert bytes([IAC, WILL, 1]) in r, f"no telnet negotiation after the gate ate the client's opening: {r[-80:]!r}"
        assert bytes([IAC, DO, 0]) in r, f"BINARY refused before the first AT: {r!r}"
        assert bytes([IAC, DONT, 0]) not in r and bytes([IAC, WONT, 0]) not in r, r
        got = strip232(rd(v, 4.0, until=b"CONNECT"))
        assert b"CONNECT" in got, got
        c.sendall(bytes([IAC, DO, 0]))                   # accept their WILL BINARY
        rd(c, 0.5); rd(v, 0.5)
        # IAC IAC split across two segments is one 0xFF
        c.sendall(b"abc\xff"); time.sleep(0.3); c.sendall(b"\xffdef")
        got = strip232(rd(v, 1.5, until=b"def"))
        assert got == b"abc\xffdef", f"split IAC IAC gave {got!r}"
        # a command split after IAC WILL must not leak its option byte (0x18 = CAN)
        c.sendall(bytes([IAC, WILL])); time.sleep(0.3); c.sendall(b"\x18Z")
        got = strip232(rd(v, 1.5, until=b"Z"))
        assert got == b"Z", f"split option leaked into the data: {got!r}"
        # C64 -> caller: 8 bits, 0xFF doubled on the wire
        v.sendall(b"\xc1\xc2\xff\xff")                   # ip232 doubles 0xFF itself
        got = rd(c, 1.5)
        assert b"\xc1\xc2\xff\xff" in got, f"caller got {got!r}"
        # the same DO twice must not be answered twice (no negotiation loop)
        rd(c, 0.3)
        c.sendall(bytes([IAC, DO, 1, IAC, DO, 1]))
        assert rd(c, 0.8) == b"", "repeated DO ECHO was answered again"
        c.close()
        strip232(rd(v, 3.0, until=b"NO CARRIER"))
        time.sleep(5.5)                                  # per-IP rate limit
        # a raw (non-telnet) caller: 0xFF in mid-session is data
        c = srv.caller(); rd(c, 0.8)
        c.sendall(b"\x08\x08"); rd(c, 1.5)
        got = strip232(rd(v, 4.0, until=b"CONNECT"))
        assert b"CONNECT" in got, got
        c.sendall(b"plain"); time.sleep(0.3); c.sendall(b"\xffA\xff\xfbB")
        got = strip232(rd(v, 1.5, until=b"B"))
        assert got.endswith(b"plain\xffA\xff\xfbB"), f"raw caller lost bytes: {got!r}"
        c.close()
        assert srv.alive()
    finally:
        srv.stop()


@test("line stays responsive: AT during a caller's gate, caller leaving during RING, one result per command")
def t_responsive():
    srv = Server("-x")
    try:
        v = srv.vice()
        v.sendall(b"ATE0\r"); rd(v, 1.0, until=b"OK")
        c = srv.caller()                                  # sits in the gate
        time.sleep(0.5)
        t0 = time.time()
        v.sendall(b"ATI0\r")
        r = strip232(rd(v, 3.0, until=b"OK"))
        assert b"TCPSER" in r and time.time() - t0 < 2.0, f"C64 was blocked by a caller in the gate: {r!r} after {time.time()-t0:.1f}s"
        # BBS hangs up its idle modem while a caller is in the gate: caller stays
        v.sendall(b"ATH0\r")
        r = strip232(rd(v, 1.5, until=b"OK") + rd(v, 0.5))
        assert r.count(b"OK") == 1 and b"NO CARRIER" not in r, f"idle ATH0 got {r!r}"
        c.sendall(b"\x08\x08")
        r = strip232(rd(v, 3.0, until=b"RING"))
        assert b"RING" in r, f"caller in the gate was dropped by ATH0: {r!r}"
        c.close()                                         # gives up while it rings
        time.sleep(2.5); rd(v, 0.2)
        r = strip232(rd(v, 5.0))
        assert b"RING" not in r and b"OK" not in r and b"NO CARRIER" not in r, f"after the caller left during RING: {r!r}"
        # ATL0 is valid; A/ repeats once
        v.sendall(b"ATM0L0\r")
        assert b"OK" in strip232(rd(v, 1.5, until=b"OK"))
        v.sendall(b"ATI0\r"); rd(v, 1.5, until=b"OK")
        v.sendall(b"A/")
        r = strip232(rd(v, 1.5, until=b"OK"))
        assert r.count(b"TCPSER") == 1, r
        v.sendall(b"/")
        r = strip232(rd(v, 1.0))
        assert b"TCPSER" not in r, f"a second '/' repeated the command again: {r!r}"
        assert srv.alive()
    finally:
        srv.stop()


@test("stalled caller: a peer that stops reading is hung up and the line is free again")
def t_stall():
    srv = Server("-i", "S0=1")
    try:
        v = srv.vice()
        c = srv.caller()
        c.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        got = strip232(rd(v, 4.0, until=b"CONNECT"))
        assert b"CONNECT" in got, got
        # the caller never reads again; the BBS keeps talking
        v.setblocking(False)
        chunk = b"X" * 65536
        end = time.time() + 45
        dropped = False
        buf = b""
        while time.time() < end and not dropped:
            try:
                v.send(chunk)
            except (BlockingIOError, OSError):
                pass
            try:
                d = v.recv(4096)
                buf += d
                if b"NO CARRIER" in strip232(buf):
                    dropped = True
            except (BlockingIOError, OSError):
                time.sleep(0.2)
        assert dropped, "caller that stopped reading was never hung up (line wedged)"
        assert b"not reading" in srv.logtext(), "no log line about the stalled caller"
        v.setblocking(True)
        c.close()
        time.sleep(5.5)
        rd(v, 1.0)
        c2 = srv.caller()
        got = strip232(rd(v, 6.0, until=b"CONNECT"))
        assert b"CONNECT" in got, f"line not usable after the stall: {got!r}"
        c2.close()
        assert srv.alive()
    finally:
        srv.stop()


@test("max session (-m 1): an idle caller is cut at the limit")
def t_max_session():
    srv = Server("-m", "1", "-i", "S0=1")
    try:
        v = srv.vice()
        c = srv.caller()
        got = strip232(rd(v, 4.0, until=b"CONNECT"))
        assert b"CONNECT" in got, got
        t0 = time.time()
        r = strip232(rd(v, 75.0, until=b"NO CARRIER"))
        took = time.time() - t0
        assert b"NO CARRIER" in r and 50 < took < 70, f"-m 1: {r!r} after {took:.0f}s"
        expect_closed(c)
        c.close()
    finally:
        srv.stop()


@test("web console: Host header guard (DNS rebinding), --web-host, token never logged, timed blocks exist and clear")
def t_web_guard():
    wport = free_port()
    srv = Server("-x", "-H", str(wport))
    def http(port, req):
        s = socket.create_connection(("127.0.0.1", port))
        s.sendall(req); r = rd(s, 2.0); s.close(); return r
    try:
        assert wait_port(wport)
        r = http(wport, b"GET /api/status HTTP/1.1\r\nHost: evil.example:%d\r\n\r\n" % wport)
        assert r.startswith(b"HTTP/1.1 403"), f"foreign Host name was served: {r[:80]!r}"
        for host in (b"127.0.0.1:%d" % wport, b"localhost:%d" % wport, b"localhost"):
            r = http(wport, b"GET /api/status HTTP/1.1\r\nHost: " + host + b"\r\n\r\n")
            assert r.startswith(b"HTTP/1.1 200"), (host, r[:80])
        # connection flood: FLOOD_HITS rate-limited connects earn a timed block
        # (the first one fails the gate; the rest arrive inside the rate limit)
        for _ in range(9):
            c = srv.caller(); c.close(); time.sleep(0.2)
        time.sleep(0.5)
        r = http(wport, b"GET /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n")
        assert b'"kind":"timed"' in r.replace(b" ", b""), f"no timed block after a flood: {r[r.find(b'blocklist'):][:200]!r}"
        r = http(wport, b"POST /api/unblock HTTP/1.1\r\nHost: localhost\r\nX-Requested-With: tcpser\r\n\r\n")
        assert r.startswith(b"HTTP/1.1 200"), r[:80]
        r = http(wport, b"GET /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n")
        assert b'"kind":"timed"' not in r.replace(b" ", b""), "timed block not cleared"
    finally:
        srv.stop()
    wport = free_port()
    srv = Server("-H", str(wport), "--web-host", "bbs.example")
    try:
        assert wait_port(wport)
        r = http(wport, b"GET /api/status HTTP/1.1\r\nHost: bbs.example\r\n\r\n")
        assert r.startswith(b"HTTP/1.1 200"), r[:80]
    finally:
        srv.stop()
    wport = free_port()
    srv = Server("-H", str(wport), env={"TCPSER_DASH_TOKEN": "S3cretTok"})
    try:
        assert wait_port(wport)
        r = http(wport, b"GET /?token=S3cretTok HTTP/1.1\r\nHost: bbs.example\r\n\r\n")
        assert r.startswith(b"HTTP/1.1 302"), r[:80]
        http(wport, b"GET /../x?token=S3cretTok HTTP/1.1\r\nHost: x\r\n\r\n")
        time.sleep(0.3)
        assert b"S3cretTok" not in srv.logtext(), "the web token was written to the log"
    finally:
        srv.stop()


@test("allowlist from the web console: allow an IP, it still passes the gate but is never blocked, remove it again")
def t_allow_api():
    wport = free_port()
    srv = Server("-x", "-I", "-H", str(wport))
    path = os.path.join(srv.tmp, "allowlist")
    with open(path, "w") as f:
        f.write("# friends\n203.0.113.9")          # a comment, and no newline at the end
    def http(req):
        s = socket.create_connection(("127.0.0.1", wport))
        s.sendall(req); r = rd(s, 2.0); s.close(); return r
    post = lambda p, hdr=b"X-Requested-With: tcpser\r\n": http(b"POST " + p + b" HTTP/1.1\r\nHost: localhost\r\n" + hdr + b"\r\n")
    status = lambda: http(b"GET /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n").replace(b" ", b"")
    try:
        assert wait_port(wport)
        assert post(b"/api/allow/127.0.0.1", b"").startswith(b"HTTP/1.1 403"), "allow without the CSRF header was accepted"
        for bad in (b"999.1.1.1", b"1.2.3", b"evil", b"1.2.3.4%0a5.6.7.8"):
            r = post(b"/api/allow/" + bad)
            assert not r.startswith(b"HTTP/1.1 200"), f"bad address accepted: {bad!r}"
        r = post(b"/api/allow/127.0.0.1")
        assert r.startswith(b"HTTP/1.1 200") and b'"changed":true' in r, r[:200]
        assert b'"changed":false' in post(b"/api/allow/127.0.0.1"), "adding twice changed the file again"
        # CSRF: the guard header must be a real header. A cross-site form post
        # (text/plain) can put the same line in the BODY; that must not count.
        r = http(b"POST /api/allow/203.0.113.66 HTTP/1.1\r\nHost: localhost\r\nContent-Type: text/plain\r\nContent-Length: 31\r\n\r\nx=1\r\nX-Requested-With: tcpser\r\n")
        assert r.startswith(b"HTTP/1.1 403"), f"CSRF header smuggled in the body was accepted: {r[:80]!r}"
        # and a browser that says the request is cross-site is refused even with the header
        r = post(b"/api/allow/203.0.113.66", b"X-Requested-With: tcpser\r\nOrigin: http://evil.example\r\n")
        assert r.startswith(b"HTTP/1.1 403"), f"cross-site Origin accepted: {r[:80]!r}"
        r = post(b"/api/allow/203.0.113.66", b"X-Requested-With: tcpser\r\nSec-Fetch-Site: cross-site\r\n")
        assert r.startswith(b"HTTP/1.1 403"), f"Sec-Fetch-Site: cross-site accepted: {r[:80]!r}"
        assert "203.0.113.66" not in open(path).read()
        r = post(b"/api/allow/127.0.0.1", b"X-Requested-With: tcpser\r\nOrigin: http://localhost\r\nSec-Fetch-Site: same-origin\r\n")
        assert r.startswith(b"HTTP/1.1 200"), f"same-origin POST refused: {r[:80]!r}"
        # a request that arrives in two segments is still one request
        s2 = socket.create_connection(("127.0.0.1", wport))
        s2.sendall(b"GET /metrics HTTP/1.1\r\n"); time.sleep(0.3); s2.sendall(b"Host: localhost\r\n\r\n")
        r = rd(s2, 2.0); s2.close()
        assert r.startswith(b"HTTP/1.1 200"), f"split request refused: {r[:80]!r}"
        for m in (b"tcpser_connections_total ", b"tcpser_gate_pass_total ", b"tcpser_gate_fail_total ", b"tcpser_bytes_in_total ",
                  b"tcpser_bytes_out_total ", b"tcpser_uptime_seconds ", b"tcpser_connected ", b'tcpser_line_connected{line="0"} '):
            assert b"\n" + m in r, f"/metrics is missing {m!r}"
        r = http(b"HEAD /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n")
        assert r.startswith(b"HTTP/1.1 200") and r.endswith(b"\r\n\r\n"), f"HEAD returned a body: {r[-60:]!r}"
        text = open(path).read()
        assert text == "# friends\n203.0.113.9\n127.0.0.1\n", f"allowlist file: {text!r}"
        assert b'"allowlist":["203.0.113.9","127.0.0.1"]' in status(), "allowlist missing from /api/status"
        # allowed is not exempt from the gate: no ring until two BACKSPACEs
        v = srv.vice(); c = srv.caller()
        r = rd(v, 2.5, until=b"RING")
        assert b"RING" not in r, f"allowed caller got through without the gate: {r!r}"
        seen = rd(c, 0.5)
        assert b"READY." in seen, f"allowed caller did not get the pre-connect banner: {seen[:80]!r}"
        c.sendall(b"\x14\x14")
        r = rd(v, 4.0, until=b"RING")
        assert b"RING" in r, f"allowed caller passed the gate but the modem did not ring: {r!r}"
        c.close(); v.close(); time.sleep(0.5)
        r = post(b"/api/unallow/127.0.0.1")
        assert r.startswith(b"HTTP/1.1 200") and b'"changed":true' in r, r[:200]
        text = open(path).read()
        assert text == "# friends\n203.0.113.9\n", f"allowlist file after removal: {text!r}"
        assert b'"allowlist":["203.0.113.9"]' in status()
        assert srv.alive()
    finally:
        srv.stop()


@test("terminal dashboard (-M) on a pty: pages, resize, arrow keys are not hotkeys, hostile bytes never reach the terminal")
def t_tui():
    import pty, fcntl, termios, struct
    wport, vport, cport = free_port(), free_port(), free_port()
    tmp = tempfile.mkdtemp(prefix="tcpser-tui-")
    m, sl = pty.openpty()
    def size(rows, cols):
        fcntl.ioctl(m, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
    size(45, 140)
    e = dict(os.environ)
    e.update(TCPSER_BLOCKLIST=os.path.join(tmp, "bl"), TCPSER_ALLOWLIST=os.path.join(tmp, "al"), TERM="xterm-256color", LANG="en_US.UTF-8")
    e.setdefault("ASAN_OPTIONS", "halt_on_error=0:detect_leaks=0")
    p = subprocess.Popen([BIN, "-v", str(vport), "-p", str(cport), "-i", "S0=1", "-M", "-H", str(wport)],
                         stdin=sl, stdout=sl, stderr=sl, env=e, start_new_session=True)
    os.close(sl)
    fcntl.fcntl(m, fcntl.F_SETFL, os.O_NONBLOCK)
    out = bytearray()
    def pump(t):
        end = time.time() + t
        while time.time() < end:
            try:
                out.extend(os.read(m, 65536))
            except (BlockingIOError, OSError):
                time.sleep(0.02)
    try:
        assert wait_port(wport) and wait_port(cport), "tcpser -M did not start on a pty"
        pump(0.5)
        assert b"TCPSER" in out, "no dashboard frame"
        # hostile request lines: raw ESC, C1 controls as UTF-8, and a truncated UTF-8 lead byte at the cut point
        for junk in (b"A" * 16 + b"\x1b]0;PWNED\x07\x1b[2J", b"A" * 16 + b"\xc2\x9b31mINJ\xc2\x9d0;T\xc2\x9c", b"C" * 49 + b"\xf0" + b"D" * 40):
            s = socket.create_connection(("127.0.0.1", wport)); s.sendall(junk + b" / HTTP/1.1\r\nHost: localhost\r\n\r\n"); rd(s, 0.5); s.close()
        # a call with every byte value in both directions
        v = socket.create_connection(("127.0.0.1", vport)); time.sleep(0.2)
        c = socket.create_connection(("127.0.0.1", cport))
        rd(v, 3.0, until=b"CONNECT")
        c.sendall(bytes(range(256)) * 2); v.sendall(bytes(range(255)) * 2)
        pump(0.6)
        for rows, cols in ((24, 80), (5, 20), (16, 60), (100, 300), (30, 100), (45, 124)):
            size(rows, cols); os.kill(p.pid, signal.SIGWINCH); pump(0.25)
        del out[:]
        os.write(m, b"\x1b[A"); pump(0.5)            # Up arrow: must not be read as ESC, '[', 'A'
        assert b"ALLOW " not in out, "an arrow key was read as the A hotkey"
        for k in (b"g", b"g", b"b", b"x", b"n", b"b", b"?", b"s", b"p", b"p", b"p", b"p", b"a", b"n", b"h", b"n", b"\x1bOP", b"7"):
            os.write(m, k); pump(0.15)
        c.close(); v.close(); pump(0.6)
        assert p.poll() is None, "tcpser died under the terminal dashboard"
        assert b"PWNED" not in out and b"\xc2\x9b" not in out and b"\x1b]" not in out, "caller-controlled control bytes reached the terminal"
        # M then Y: maintenance on, a new caller gets the notice and is not put through; M then Y again: off
        os.write(m, b"m"); pump(0.2); os.write(m, b"y"); pump(0.4)
        c2 = socket.create_connection(("127.0.0.1", cport)); got = rd(c2, 2.0, until=b"LATER"); c2.close()
        assert b"MAINTENANCE" in got, f"M did not turn maintenance on: caller got {got[:60]!r}"
        os.write(m, b"m"); pump(0.2); os.write(m, b"y"); pump(0.4)
        s3 = socket.create_connection(("127.0.0.1", wport)); s3.sendall(b"GET /api/status HTTP/1.1\r\nHost: localhost\r\n\r\n"); st = rd(s3, 2.0); s3.close()
        assert b'"maintenance":false' in st.replace(b" ", b""), "M did not turn maintenance off again"
        os.write(m, b"q"); pump(0.3); os.write(m, b"y"); pump(1.0)
        try:
            p.wait(5)
        except subprocess.TimeoutExpired:
            raise AssertionError("Q then Y did not quit")
        pump(0.3)
        assert not SAN_RE.search(bytes(out)), "sanitizer report:\n" + bytes(out).decode(errors="replace")[-3000:]
    finally:
        if p.poll() is None:
            p.kill(); p.wait()
        os.close(m)


@test("all lines busy (-B): the busy screen arrives whole and the caller is held for --busy-hold before the hang-up")
def t_busy_hold():
    tmp = tempfile.mkdtemp(prefix="tcpser-busy-")
    art = os.path.join(tmp, "busy.seq")
    payload = bytes(range(1, 255)) * 8          # 2032 bytes, every value a .seq can hold
    with open(art, "wb") as f:
        f.write(payload)
    srv = Server("-i", "S0=1", "-B", art, "--busy-hold", "2")
    try:
        v = srv.vice()
        first = srv.caller()
        rd(v, 3.0, until=b"CONNECT")            # the only line is taken
        t0 = time.time()
        second = srv.caller()
        got = b""
        second.settimeout(6)
        while True:
            try:
                d = second.recv(4096)
            except socket.timeout:
                raise AssertionError("busy caller was never hung up")
            if not d:
                break
            got += d
        held = time.time() - t0
        assert got == payload, f"busy screen damaged: {len(got)} of {len(payload)} bytes"
        assert 1.5 < held < 4.5, f"busy caller was hung up after {held:.1f}s, expected about 2"
        # a caller who leaves on their own frees the hold slot at once; the line still works
        third = srv.caller(); third.close()
        first.sendall(b"still here"); r = rd(v, 2.0)
        assert b"still here" in strip232(r), f"first call was disturbed: {r!r}"
        first.close(); v.close()
        assert srv.alive()
    finally:
        srv.stop()


@test("ip232: DCD state is sent to an emulator when it attaches")
def t_ip232_attach():
    srv = Server("-i", "&C0")
    try:
        v = srv.vice()
        r = rd(v, 1.5)
        assert b"\xff\x01" in r, f"no DCD-on code after attach with &C0: {r!r}"
        v.sendall(b"\xff")  # emulator leaves halfway through an escape
        v.close(); time.sleep(0.5)
        v = srv.vice()
        r = rd(v, 1.5)
        assert b"\xff\x01" in r, f"no DCD-on code after re-attach: {r!r}"
        v.sendall(b"AT\r")
        assert b"OK" in rd(v, until=b"OK"), "previous emulator swallowed first byte"
    finally:
        srv.stop()



@test("preflight: bindings, modem assignments, credentials and reported speed")
def t_preflight():
    def check(*args):
        return subprocess.run([BIN, "check", *args], capture_output=True, timeout=5,
                              env=dict(os.environ, GATE_TEST="g" * 64))
    for value in ("0", "65536", "abc", ":123", "127.0.0.1:", "localhost:99oops"):
        assert check("-v", value).returncode == 2, value
    for args in (["-p", "6400:1"], ["-p", "6400:0,3"], ["-p", "6400:bad"], ["-p", "1:"],
                 ["-p", "1:0,,0"], ["-p", "1:-1"], ["-p", "1", "-p", "1"],
                 ["--listen-bind", "abc"], ["--ip232-bind", "invalid"], ["-Z"],
                 ["-H", "80", "--web-bind", "bad"], ["-H", "80", "--web-bind", "0.0.0.0"],
                 ["-H", "80", "--web-traffic"], ["-H", "80", "--web-token", "x" * 128],
                 ["-H", "80", "--web-bind", "0.0.0.0", "--web-token", "ok", "--web-traffic"],
                 ["--allowlist", "relative"], ["--blocklist", "/tmp"], ["-e", "https://example.org/\n"],
                 ["-k", "env:GATE_TEST"], ["-k", "bad\ncode"], ["-O", "."], ["-Y", "."]):
        r = check("-v", "123", *args)
        assert r.returncode == 2 and b"g" * 64 not in r.stderr, (args, r.stderr)
    r = check("-v", "localhost:123", "-S", "2400", "-p", "6400:0",
              "-H", "80", "--web-bind", "0.0.0.0", "--web-token", "test-token")
    assert r.returncode == 0 and b"test-token" not in r.stdout, r.stderr
    for text in (b"127.0.0.1:6400", b"127.0.0.1:123", b"CONNECT says 2400"):
        assert text in r.stdout, r.stdout

    with tempfile.TemporaryDirectory() as tmp:
        cfg = Path(tmp, "privacy.conf")
        cfg.write_text("web = 8080\nweb-traffic = no\n[line]\nip232 = 25232\n")
        env = dict(os.environ, TCPSER_DASH_TRAFFIC="1", TCPSER_DASH_TOKEN="demo")
        def mode(*args):
            result = subprocess.run([BIN, "check", *args], env=env, capture_output=True, timeout=5)
            assert result.returncode == 0, result.stderr
            return result.stdout
        assert b"web metadata only" in mode("--config", str(cfg))
        assert b"web metadata only" in mode("--web-traffic", "--config", str(cfg))
        assert b"web payload previews ON" in mode("--config", str(cfg), "--web-traffic")
        env["TCPSER_DASH_TRAFFIC"] = "typo"
        assert b"web metadata only" in mode("-v", "25232", "-H", "8080")


@test("console sign-in, session cookie, HEAD events, sign-out and private gate input")
def t_signin():
    port = free_port()
    token = "Test-Dashboard-Token"
    srv = Server("-H", str(port), "--web-traffic", "-k", "env:GATE_TEST", "-t", "i",
                 env={"TCPSER_DASH_TOKEN": token, "GATE_TEST": "MyGatePass"})
    try:
        auth = {"X-Tcpser-Token": token}
        assert web(port, "/api/login", "POST", auth)[0] == 403
        auth["X-Requested-With"] = "tcpser"
        wrong = dict(auth, **{"X-Tcpser-Token": "wrong"})
        assert web(port, "/api/login", "POST", wrong)[0] == 401
        code, hdr, body = web(port, "/api/login", "POST", auth)
        assert code == 204 and not body
        cookie = hdr["Set-Cookie"]
        assert "HttpOnly" in cookie and "SameSite=Strict" in cookie and "Max-Age" not in cookie
        user = {"Cookie": cookie.split(";")[0], "X-Requested-With": "tcpser"}
        assert web(port, "/api/events", "HEAD", user)[0] == 200
        assert web(port, "/metrics", headers=auth)[0] == 200
        with srv.vice() as v, srv.caller() as c:
            c.sendall(b"MyGatePass\r")
            assert b"RING" in rd(v, 4, until=b"RING")
            code, _, data = web(port, "/api/status", headers=user)
            assert code == 200
            snap = json.loads(data)
            assert snap["traffic_content"] and snap["stats"]["gate_pass"] == 1
            assert not [t for t in snap["traffic"] if t["dir"] == "in" and base64.b64decode(t["raw"])]
            assert b"MyGatePass" not in srv.logtext() and token.encode() not in srv.logtext()
            action = "/api/line/0/hangup"
            user["X-Tcpser-Call"] = "old-call"
            assert web(port, action, "POST", user)[0] == 409
            user["X-Tcpser-Call"] = snap["lines"][0]["call_id"]
            assert web(port, action, "POST", user)[0] == 200
            expect_closed(c)
        code, hdr, _ = web(port, "/api/logout", "POST", user)
        assert code == 204 and "Max-Age=0" in hdr["Set-Cookie"]
        assert web(port, "/api/status", headers=user)[0] == 401
    finally:
        srv.stop()


@test("stats and CSV survive a headless restart, including history order and byte counts")
def t_persistence():
    with tempfile.TemporaryDirectory() as tmp:
        stats, csv = Path(tmp, "stats"), Path(tmp, "calls.csv")
        stats.write_text("connections=9\nhistory=192.0.2.2,200,202,2,3,4,5\nhistory=192.0.2.1,100,101,1,3,3,4\n")
        for _ in range(2):
            srv = Server("-Y", str(stats), "-O", str(csv), "-i", "S0=1")
            try:
                assert os.stat(srv.log).st_mode & 0o077 == 0
                with srv.vice() as v, srv.caller() as c:
                    assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
                    c.sendall(b"hello")
                    assert b"hello" in rd(v, until=b"hello")
                    v.sendall(b"world")
                    assert b"world" in rd(c, until=b"world")
                    c.close()
                    assert b"NO CARRIER" in rd(v, 4, until=b"NO CARRIER")
            finally:
                assert srv.stop() == 0
        data = stats.read_text()
        assert "connections=11\n" in data and data.index("192.0.2.2") < data.index("192.0.2.1"), data
        assert all(path.stat().st_mode & 0o077 == 0 for path in (stats, csv))
        rows = csv.read_text().splitlines()
        ends = [r for r in rows if ",HANGUP," in r]
        assert len(ends) == 2 and all(r.endswith(",5,5") for r in ends), rows
        assert sum(r.startswith("timestamp,") for r in rows) == 1, rows


@test("second line inherits auto-answer, and explicit port routing reaches only that modem")
def t_multiline():
    v2, c2 = free_port(), free_port()
    srv = Server("-i", "S0=1", "-v", str(v2), "-p", f"{c2}:1")
    try:
        with srv.vice() as first, socket.create_connection(("127.0.0.1", v2)) as second:
            with socket.create_connection(("127.0.0.1", c2)) as caller:
                assert b"CONNECT" in rd(second, 4, until=b"CONNECT"), "init string not inherited"
                assert b"RING" not in rd(first, 0.3)
    finally:
        srv.stop()


@test("default config, automatic preflight, overlapping listeners and doctor")
def t_startup():
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        local, other = base / "tcpser.conf", base / "override.conf"
        log, csv = base / "launch.log", base / "calls.csv"
        caller, emulator = free_port(), free_port()
        prefix = f"log-file = {log}\nconnlog = {csv}\nlisten = {caller}\n"
        local.write_text(prefix + f"[line]\nip232 = {emulator}\n")
        other.write_text(prefix + f"web = {caller}\n[line]\nip232 = {emulator}\n")
        def run(*args, **env):
            return subprocess.run([os.path.abspath(BIN), *args], cwd=tmp, capture_output=True,
                                  env=dict(os.environ, **env), timeout=5)
        for args in ([], ["check"], ["check", "--config", str(local)]):
            result = run(*args)
            assert result.returncode == 0 and b"configuration is valid" in result.stdout, result
        r = run(TCPSER_CONFIG=str(other))
        assert r.returncode == 2 and b"overlaps" in r.stderr, r
        assert run(TCPSER_CONFIG=str(base / "missing.conf")).returncode == 2
        for args in (["--config", str(other)], ["--config", str(local), "-H", str(emulator)],
                     ["-v", "127.0.0.1:1234", "--listen-bind", "0.0.0.0", "-p", "1234"],
                     ["-v", "1234", "-v", "1234"], ["-v", "1234", "-Y", str(csv), "-O", str(csv)]):
            r = run(*args)
            assert r.returncode == 2, (args, r)
        assert not log.exists() and not csv.exists()
        assert run("check", "-v", "127.0.0.2:1234", "-p", "1234").returncode == 0
        assert run("doctor").returncode == 0
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", caller))
            sock.listen()
            assert run().returncode == 0  # default check never binds
            r = run("doctor")
            assert r.returncode == 1 and b"1 issue" in r.stdout, r
        assert run("doctor", "-d", str(base / "missing")).returncode == 1
        assert not log.exists() and not csv.exists()
        local.write_text("")
        assert run().returncode == 2


def wait_line(port, index, state, link=None):
    until = time.monotonic() + 4
    lines = []
    while time.monotonic() < until:
        status, _, body = web(port, "/api/status")
        assert status == 200
        lines = json.loads(body)["lines"]
        for line in lines:
            if line["id"] == index and line["state"] == state and (link is None or line["link"] == link):
                return line
        time.sleep(0.05)
    raise AssertionError(f"line {index} did not reach {state}/{link}: {lines}")


@test("line state: gate, ring, answer, shutdown, per-line routes and metrics")
def t_line_phases():
    port, modem2, caller2 = free_port(), free_port(), free_port()
    with tempfile.TemporaryDirectory() as tmp:
        csv, stats = Path(tmp, "calls.csv"), Path(tmp, "stats")
        srv = Server("-H", str(port), "-O", str(csv), "-Y", str(stats), "-x",
                     "-v", str(modem2), "--no-gate", "-p", f"{caller2}:1")
        try:
            a = wait_line(port, 0, "idle", "waiting")
            b = wait_line(port, 1, "idle", "waiting")
            assert a["gate"]["mode"] == "backspace" and b["gate"]["mode"] == "off"
            assert a["ports"] == [srv.cport] and b["ports"] == [srv.cport, caller2], (a, b)
            with srv.vice() as v, srv.caller() as c:
                gate = wait_line(port, 0, "gating", "attached")
                assert gate["caller_port"] == srv.cport and not gate["dcd"]
                assert gate["direction"] == "inbound" and gate["since"] is None
                c.sendall(b"\x14\x14")
                assert b"RING" in rd(v, 3, until=b"RING")
                ring = wait_line(port, 0, "ringing")
                assert not ring["dcd"] and ring["since"] is None and ring["session_s"] == 0
                assert ",CONNECTED," not in csv.read_text()
                metrics = web(port, "/metrics")[2]
                assert b'tcpser_line_state{line="0",state="ringing"} 1' in metrics
                assert b'tcpser_line_connected{line="0"} 0' in metrics
                assert b'tcpser_line_attached{line="1"} 0' in metrics
                v.sendall(b"ATA\r")
                assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
                online = wait_line(port, 0, "connected")
                assert online["dcd"] and online["since"] and online["call_id"] == ring["call_id"] == gate["call_id"]
                c.sendall(b"hello")
                assert b"hello" in rd(v, 2, until=b"hello")
                rc = srv.stop(expect_carrier_loss=v)
                assert rc == 0, f"shutdown returned {rc}"
            events = [row.split(",")[2] for row in csv.read_text().splitlines()[1:]]
            assert events == ["GATE_PASS", "CONNECTED", "HANGUP"], events
            assert "history=127.0.0.1," in stats.read_text()
        finally:
            srv.stop()


@test("line state: outbound dial, forced DCD, remote hangup and emulator detach")
def t_outbound_status():
    port = free_port()
    srv = Server("-H", str(port), "-i", "&C0")
    try:
        with socket.socket() as dest, srv.vice() as v:
            dest.bind(("127.0.0.1", 0))
            dest.listen(1)
            dest.settimeout(6)
            assert wait_line(port, 0, "idle", "attached")["dcd"]
            v.sendall(b"ATS8=1\r")
            assert b"OK" in rd(v, 2, until=b"OK")
            v.sendall(b"ATDT,127.0.0.1:%d\r" % dest.getsockname()[1])
            dialing = wait_line(port, 0, "dialing")
            assert dialing["direction"] == "outbound" and dialing["peer"] is None
            with dest.accept()[0]:
                assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
                line = wait_line(port, 0, "connected")
                assert line["direction"] == "outbound" and line["caller_port"] is None
                assert line["peer"] == "127.0.0.1"
                assert line["setup_ms"] >= 0
            assert b"NO CARRIER" in rd(v, 3, until=b"NO CARRIER")
            assert wait_line(port, 0, "idle")["peer"] is None
        wait_line(port, 0, "idle", "waiting")
        assert json.loads(web(port, "/api/status")[2])["analytics"]["calls"] == 0
    finally:
        srv.stop()


@test("viewer sessions hide traffic and reject actions, logout revokes a live stream")
def t_viewer():
    port = free_port()
    token = "sample-operator"
    viewer = "sample-viewer"
    env = {"TCPSER_DASH_TOKEN": token, "TCPSER_DASH_VIEW_TOKEN": viewer}
    for owner in ("", viewer):
        result = subprocess.run([BIN, "check", "-v", "25232", "-H", str(port)], capture_output=True,
                                env=dict(os.environ, TCPSER_DASH_VIEW_TOKEN=viewer, TCPSER_DASH_TOKEN=owner))
        assert result.returncode == 2 and viewer.encode() not in result.stderr
    srv = Server("-H", str(port), "--web-traffic", "-i", "S0=1", env=env)
    def login(value):
        headers = {"X-Requested-With": "tcpser", "X-Tcpser-Token": value}
        code, h, _ = web(port, "/api/login", "POST", headers)
        assert code == 204
        cookie = h["Set-Cookie"].split(";")[0]
        assert re.fullmatch(r"tcpser_dash=[0-9a-f]{64}", cookie)
        return {"Cookie": cookie, "X-Requested-With": "tcpser"}
    try:
        admin, view = login(token), login(viewer)
        assert admin != view and view != login(viewer)
        assert web(port, "/api/status", headers={"Cookie": "tcpser_dash=" + token})[0] == 401
        with srv.vice() as v, srv.caller() as c:
            assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
            c.sendall(b"hello")
            assert b"hello" in rd(v, until=b"hello")
            full = json.loads(web(port, "/api/status", headers=admin)[2])
            limited = json.loads(web(port, "/api/status", headers=view)[2])
            assert full["access"] == "operator" and any(t["raw"] for t in full["traffic"])
            assert limited["access"] == "viewer" and not limited["traffic_content"]
            assert limited["traffic"] and all(t["raw"] is None for t in limited["traffic"])
            assert web(port, "/metrics", headers={"X-Tcpser-Token": viewer})[0] == 200
            for path in ("/api/unblock", "/api/line/0/hangup", "/api/allow/192.0.2.3", "/api/unallow/192.0.2.3"):
                assert web(port, path, "POST", view)[0] == 403
            stream = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
            stream.request("GET", "/api/events", headers=view)
            response = stream.getresponse()
            assert response.status == 200
            event = response.readline()
            while event and not event.startswith(b"data: "):
                event = response.readline()
            assert json.loads(event[6:])["access"] == "viewer"
            assert web(port, "/api/logout", "POST", view)[0] == 204
            assert web(port, "/metrics", headers=view)[0] == 401
            assert not response.read().strip(), "a revoked stream received further events"
            stream.close()
            assert web(port, "/api/status", headers=admin)[0] == 200
    finally:
        srv.stop()


@test("1.6 receive-only: inherited policy survives resets, rejects redial, accepts inbound")
def t_receive_only():
    port = free_port()
    check = [BIN, "check", "-v", str(free_port()), "--receive-only"]
    assert subprocess.run(check + ["-D", "127.0.0.1:6400"], capture_output=True).returncode == 2
    with tempfile.TemporaryDirectory() as tmp:
        cfg = Path(tmp, "lines.conf")
        cfg.write_text(f"[line]\nip232 = {free_port()}\nreceive-only = yes\n"
                       f"[line]\nip232 = {free_port()}\n[line]\nip232 = {free_port()}\nreceive-only = no\n")
        result = subprocess.run([BIN, "check", "--config", str(cfg)], capture_output=True)
        assert result.returncode == 0 and result.stdout.count(b"[receive only]") == 2, result
    srv = Server("-H", str(port), "--receive-only", "-v", str(free_port()), "--allow-dial")
    try:
        assert wait_line(port, 0, "idle")["receive_only"]
        assert not wait_line(port, 1, "idle")["receive_only"]
        assert web(port, "/api/screen/0")[0] == 403
        with srv.vice() as v, socket.socket() as dest:
            dest.bind(("127.0.0.1", 0))
            dest.listen(1)
            for cmd in (b"ATZ", b"AT&F"):
                v.sendall(cmd + b"\r")
                assert b"OK" in rd(v, until=b"OK")
                for dial in (b"ATDT127.0.0.1:%d\r" % dest.getsockname()[1], b"A/", b"ATDL\r"):
                    v.sendall(dial)
                    result = rd(v, until=b"ERROR")
                    assert b"ERROR" in result, (dial, result)
            assert not select.select([dest], [], [], 0.1)[0]
            with srv.caller():
                assert b"RING" in rd(v, 3, until=b"RING")
                v.sendall(b"ATA\r")
                assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
    finally:
        srv.stop()


@test("1.6 screen: operator isolation, PETSCII, call transitions, repeat IP statistics")
def t_screen():
    port = free_port()
    owner = {"X-Tcpser-Token": "test-owner"}
    viewer = {"X-Tcpser-Token": "test-viewer"}
    env = {"TCPSER_DASH_TOKEN": "test-owner", "TCPSER_DASH_VIEW_TOKEN": "test-viewer"}
    check = [BIN, "check", "-v", str(free_port()), "--web-screen"]
    for args in ([], ["-H", str(port)], ["-H", str(port), "--web-bind", "0.0.0.0", "--web-token", "sample"]):
        assert subprocess.run(check + args, capture_output=True).returncode == 2
    srv = Server("-H", str(port), "--web-screen", "-v", str(free_port()), env=env)
    def status(headers=owner):
        return json.loads(web(port, "/api/status", headers=headers)[2])
    def screen():
        rc, headers, body = web(port, "/api/screen/0", headers=owner)
        assert rc == 200 and headers["Cache-Control"] == "no-store", (rc, body)
        frame = json.loads(body)
        return frame, base64.b64decode(frame["text"]), base64.b64decode(frame["attr"])
    try:
        assert web(port, "/api/screen/0")[0] == 401
        assert web(port, "/api/screen/0", headers=owner)[0] == 204
        assert web(port, "/api/screen/2", headers=owner)[0] == 404
        assert not status(viewer)["screen_enabled"] and status()["screen_enabled"]
        assert web(port, "/api/allow/127.0.0.1", "POST", {**owner, "X-Requested-With": "tcpser"})[0] == 200
        with srv.vice() as v:
            for n in (1, 2):
                with srv.caller() as caller:
                    assert b"RING" in rd(v, 3, until=b"RING")
                    v.sendall(b"ATA\r")
                    assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
                    line = status()["lines"][0]
                    assert [e["state"] for e in line["timeline"][:3]] == ["connected", "ringing", "gating"]
                    assert line["setup_ms"] == line["timeline"][0]["previous_ms"] >= 0
                    assert screen()[1] == b" " * 1000
                    caller.sendall(b"PRIVATE")
                    assert b"PRIVATE" in rd(v, until=b"PRIVATE")
                    for chunk in (b"\x93\x1eA\x12B", b"\x92C\r\n\x1d\x05Z\x0e"):
                        v.sendall(chunk)
                        assert chunk in rd(caller, until=chunk)
                    frame, text, attr = screen()
                    assert frame["call_id"] == line["call_id"] and frame["lower"]
                    assert text[:3] == b"ABC" and text[41] == 90 and b"PRIVATE" not in text, text[:60]
                    assert attr[:3] == bytes([5, 21, 5]) and attr[41] == 1
                    assert web(port, "/api/screen/1", headers=owner)[0] == 204
                    assert web(port, "/api/screen/0", headers=viewer)[0] == 403
                    assert not status()["traffic_content"]
                    v.sendall(b"\x93" + b"X" * 1000 + b"END")
                    assert b"END" in rd(caller, until=b"END")
                    assert screen()[1] == b"X" * 960 + b"END" + b" " * 37
                assert b"NO CARRIER" in rd(v, 3, until=b"NO CARRIER")
                assert web(port, "/api/screen/0", headers=owner)[0] == 204
                info = status()
                assert info["lines"][0]["timeline"][0]["reason"] == "remote hangup"
                stats = info["analytics"]
                assert stats["calls"] == sum(stats["hours"]) == n and len(stats["hours"]) == 24
                assert stats["unique"] == 1 and stats["returning"] == n - 1
                assert stats["longest_s"] >= stats["average_s"] >= 0
    finally:
        srv.stop()


@test("wall dashboard: protected, fresh traffic totals without IPs, logs or previews")
def t_wall_dashboard():
    port = free_port()
    env = {"TCPSER_DASH_TOKEN": "owner-test", "TCPSER_DASH_VIEW_TOKEN": "viewer-test"}
    srv = Server("-H", str(port), "--web-traffic", "--web-screen", "-i", "S0=1", env=env)
    owner = {"X-Tcpser-Token": env["TCPSER_DASH_TOKEN"], "X-Requested-With": "tcpser"}
    viewer = {"X-Tcpser-Token": env["TCPSER_DASH_VIEW_TOKEN"]}
    def board(headers):
        code, h, raw = web(port, "/api/dashboard", headers=headers)
        assert code == 200 and h["Cache-Control"] == "no-store"
        assert b"127.0.0.1" not in raw and b"192.0.2.3" not in raw and b"PRIVATE" not in raw
        d = json.loads(raw)
        assert not {"allowlist", "blocklist", "traffic", "events", "screen", "screen_enabled"} & d.keys()
        assert not {"ip232", "device", "peer", "call_id"} & d["lines"][0].keys()
        assert all("ip" not in h for h in d["history"])
        assert len(d["seconds"]) == 60 and all(len(pair) == 2 for pair in d["seconds"])
        return d
    try:
        for path in ("/dashboard", "/dashboard/", "/dashboard.html"):
            code, h, body = web(port, path)
            assert code == 200 and b"dashboard.js" in body and h["Cache-Control"] == "no-cache"
        assert web(port, "/api/dashboard")[0] == 401
        assert web(port, "/api/allow/192.0.2.3", "POST", owner)[0] == 200
        assert board(viewer)["allowed_count"] == 1
        with srv.vice() as v:
            with srv.caller() as caller:
                assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
                for sender, receiver in ((caller, v), (v, caller)):
                    sender.sendall(b"PRIVATE")
                    assert b"PRIVATE" in rd(receiver, until=b"PRIVATE")
                for credentials in (viewer, owner):
                    d = board(credentials)
                    assert d["lines"][0]["state"] == "connected"
                    assert all(sum(p[i] for p in d["seconds"]) >= 7 for i in (0, 1))
            assert b"NO CARRIER" in rd(v, 3, until=b"NO CARRIER")
            assert board(owner)["history"][0]["result"] == "CONNECTED"
            assert board(viewer)["analytics"]["calls"] == 1
    finally:
        srv.stop()


@test("single line: busy, maintenance, last caller and daily records survive restart")
def t_station():
    port = free_port()
    env = {"TCPSER_DASH_TOKEN": "owner-test", "TCPSER_DASH_VIEW_TOKEN": "viewer-test"}
    owner = {"X-Tcpser-Token": "owner-test", "X-Requested-With": "tcpser"}
    def board():
        return json.loads(web(port, "/api/dashboard", headers=owner)[2])
    with tempfile.TemporaryDirectory() as tmp:
        stats, screen = Path(tmp, "stats"), Path(tmp, "closed.seq")
        data = b"\x93\x1fBACK AT SIX\r"
        screen.write_bytes(data)
        args = ["-H", str(port), "--busy-hold", "0", "-i", "S0=1", "-Y", str(stats)]
        srv = Server(*args, "--maintenance-file", str(screen), env=env)
        try:
            assert not board()["maintenance"]
            with srv.vice() as v, srv.caller() as caller:
                assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
                with srv.caller() as busy:
                    assert b"BUSY" in rd(busy)
                path = "/api/maintenance/on"
                assert web(port, path, "POST", {"X-Tcpser-Token": "owner-test"})[0] == 403
                assert web(port, path, "POST", dict(owner, **{"X-Tcpser-Token": "viewer-test"}))[0] == 403
                assert web(port, path, "POST", owner)[0] == 200 and board()["maintenance"]
                with srv.caller() as paused:
                    assert rd(paused) == data
                caller.sendall(b"still here")
                assert b"still here" in rd(v, until=b"still here")
                v.sendall(b"yes")
                assert b"yes" in rd(caller, until=b"yes")
                time.sleep(1.05)
                caller.close()
                assert b"NO CARRIER" in rd(v, 4, until=b"NO CARRIER")
                a = board()["activity"]
                assert a["busy"] == a["peak_day"] == a["peak_24h"] == 1
                assert a["longest_s"] == a["last"]["duration_s"] >= 1
                assert a["last"]["bytes_in"] == 10 and a["last"]["bytes_out"] == 3
                assert len(a["days"]) == 90
                assert sum(d["busy"] for d in a["days"]) == sum(d["answered"] for d in a["days"]) == 1
                assert sum(d["occupied_s"] for d in a["days"]) >= 1
                assert all(d["occupied_s"] <= d["capacity_s"] for d in a["days"])
                assert any(d["date"] == a["peak_date"] and d["answered"] for d in a["days"])
        finally:
            assert srv.stop() == 0
        srv = Server(*args, "--maintenance", env=env)
        try:
            with srv.vice() as v, srv.caller() as paused:
                assert b"MAINTENANCE" in rd(paused)
                restored = board()["activity"]
                assert restored["busy"] == 1 and restored["last"]["bytes_out"] == 3
                assert restored["longest_s"] == a["longest_s"]
                assert web(port, "/api/maintenance/off", "POST", owner)[0] == 200
                with srv.caller() as caller:
                    assert b"CONNECT" in rd(v, 3, until=b"CONNECT")
                    assert board()["activity"]["peak_24h"] == 2
        finally:
            assert srv.stop() == 0


@test("1.6 demo: isolated console, no config, service data or actions")
def t_demo():
    port = free_port()
    with tempfile.TemporaryDirectory() as tmp:
        cfg = Path(tmp, "tcpser.conf")
        cfg.write_text("invalid demo setting\n")
        cmd = [os.path.abspath(BIN), "demo", "-H", str(port)]
        env = dict(os.environ, TCPSER_DASH_BIND="invalid", TCPSER_DASH_TOKEN="ignore")
        p = subprocess.Popen(cmd, cwd=tmp, stderr=subprocess.PIPE, env=env)
        try:
            assert wait_port(port)
            assert web(port, "/")[0] == 200
            assert b"Frozen Floppy" in web(port, "/demo.js")[2]
            assert web(port, "/dashboard")[0] == 200 and web(port, "/api/dashboard")[0] == 404
            assert web(port, "/api/status")[0] == web(port, "/metrics")[0] == 404
            assert web(port, "/api/login", "POST")[0] == 404
        finally:
            p.terminate()
            err = p.communicate(timeout=8)[1]
            assert not SAN_RE.search(err) and p.returncode == 0, err
        assert list(Path(tmp).iterdir()) == [cfg]
        assert subprocess.run(cmd + ["-v", "1"], capture_output=True).returncode == 2


if __name__ == "__main__":
    if not os.path.exists(BIN):
        print("binary not found:", BIN); sys.exit(2)
    print(f"tcpser tests against {BIN}")
    only = os.environ.get("TEST_FILTER", "")
    for t in TESTS:
        if only and only.lower() not in t.__name__.lower() and only.lower() not in str(t.__doc__ or "").lower():
            continue
        t()
    if not RESULTS:
        sys.exit(f"No tests matched TEST_FILTER={only!r}")
    failed = [r for r in RESULTS if not r[1]]
    print(f"\n{len(RESULTS)-len(failed)}/{len(RESULTS)} passed")
    sys.exit(1 if failed else 0)
