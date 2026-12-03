#!/usr/bin/env python3
"""The load of tools/soak.sh's `http` and `ws` soaks: a mixed, paced load on
tools/soak/server.av, every answer checked.

  client.py KIND PORT MINUTES STATE [--seed N] [--scale F]

KIND is http or ws. The client loads 127.0.0.1:PORT for MINUTES minutes
(a fraction is allowed), then stops starting requests, lets the ones in
flight end, closes every connection and, after a quiet pause, asks the
server how many WebSocket connections it still holds (it must be 0).
STATE is a JSON file rewritten about every second with the cumulative
counters and latency histograms (tools/soak/piece.py reads it each minute);
failures are appended, at most 2,000 lines, to STATE's directory's
failures.log. An answer that differs from what the server must send, a
connection closed where it must stay open, or an operation past its
deadline is a failure; the expected refusals (500 for a trapping handler,
404, 400 for a malformed head, 413 for a body over the limit, 408 for a
head that stalls, 1009 for a message over the limit) are checked
operations, not failures.

--scale multiplies every worker's rate (1.0 by default).
"""

import asyncio
import base64
import json
import os
import random
import struct
import sys
import time

HOST = "127.0.0.1"
DEADLINE = 30.0          # seconds an ordinary operation may take
REST_WAIT = 65.0         # seconds before the rest reading: past the task pool's 60 s retire window
BIG = bytes(97 + i % 26 for i in range(1024 * 1024))
MAX_BODY = 1048576
MAX_MESSAGE = 1048576

# Latency buckets in microseconds: ten a decade, 10 us to 100 s (each
# bucket's upper bound; a quantile read from them is at most 26% high).
BUCKETS = sorted({int(round(10 ** (k / 10))) for k in range(10, 81)})


class State:
    def __init__(self, path):
        self.path = path
        self.counters = {}
        self.hists = {}
        self.failures_path = os.path.join(os.path.dirname(path) or ".", "failures.log")
        self.failure_lines = 0
        if os.path.exists(self.failures_path):
            with open(self.failures_path, "rb") as f:
                self.failure_lines = f.read().count(b"\n")
        self.extra = {}

    def inc(self, name, n=1):
        self.counters[name] = self.counters.get(name, 0) + n

    def lat(self, name, seconds):
        us = seconds * 1e6
        h = self.hists.setdefault(name, {})
        for b in BUCKETS:
            if us <= b:
                break
        h[b] = h.get(b, 0) + 1

    def ok(self, scen, n=1):
        self.inc("ok", n)
        self.inc("ok." + scen, n)

    def fail(self, scen, detail):
        self.inc("fail")
        self.inc("fail." + scen)
        if self.failure_lines < 2000:
            self.failure_lines += 1
            with open(self.failures_path, "a") as f:
                f.write("%s %s %s\n" % (time.strftime("%Y-%m-%dT%H:%M:%S"), scen, str(detail)[:300]))

    def write(self, done=False):
        d = {"counters": self.counters,
             "hists": {k: {str(b): c for b, c in v.items()} for k, v in self.hists.items()},
             "done": done, "time": time.time()}
        d.update(self.extra)
        tmp = self.path + ".tmp"
        with open(tmp, "w") as f:
            json.dump(d, f)
        os.replace(tmp, self.path)


class Bad(Exception):
    pass


async def read_response(reader):
    """One HTTP/1.1 answer: (status, headers dict, body)."""
    head = await reader.readuntil(b"\r\n\r\n")
    lines = head[:-4].split(b"\r\n")
    parts = lines[0].split(b" ", 2)
    if len(parts) < 2 or not parts[0].startswith(b"HTTP/1."):
        raise Bad("bad status line %r" % lines[0][:80])
    status = int(parts[1])
    hs = {}
    for ln in lines[1:]:
        k, _, v = ln.partition(b":")
        hs[k.strip().lower()] = v.strip()
    if b"transfer-encoding" in hs:
        raise Bad("unexpected transfer-encoding")
    n = int(hs.get(b"content-length", b"0"))
    body = await reader.readexactly(n) if n else b""
    return status, hs, body


def req(method, target, body=b"", close=False):
    h = "%s %s HTTP/1.1\r\nHost: soak\r\n" % (method, target)
    if body or method == "POST":
        h += "Content-Length: %d\r\n" % len(body)
    if close:
        h += "Connection: close\r\n"
    return h.encode() + b"\r\n" + body


def sum_squares(n):
    return sum(i * i for i in range(n))


class Pacer:
    def __init__(self, interval, scale):
        self.interval = interval / scale
        self.next = time.monotonic() + random.random() * self.interval

    async def wait(self):
        now = time.monotonic()
        if self.next > now:
            await asyncio.sleep(self.next - now)
        self.next = max(self.next + self.interval, time.monotonic() - self.interval)


class Http:
    def __init__(self, st, port, stop, scale):
        self.st, self.port, self.stop, self.scale = st, port, stop, scale

    async def connect(self):
        return await asyncio.wait_for(asyncio.open_connection(HOST, self.port), DEADLINE)

    async def roundtrip(self, r, w, data):
        w.write(data)
        await w.drain()
        return await asyncio.wait_for(read_response(r), DEADLINE)

    async def worker(self, scen, interval, body):
        p = Pacer(interval, self.scale)
        conn = None
        uses = 0
        while not self.stop.is_set():
            await p.wait()
            if self.stop.is_set():
                break
            try:
                if conn is None:
                    conn = await self.connect()
                    uses = 0
                keep = await body(conn)
                uses += 1
                if not keep or uses >= 500:
                    conn[1].close()
                    conn = None
            except (Bad, OSError, asyncio.TimeoutError, asyncio.IncompleteReadError, ValueError) as e:
                self.st.fail(scen, "%s: %r" % (type(e).__name__, e))
                if conn is not None:
                    conn[1].close()
                conn = None
        if conn is not None:
            conn[1].close()

    def check(self, scen, status, body, want_status, want_body):
        if status != want_status or (want_body is not None and body != want_body):
            raise Bad("%s: status %d (want %d), body %r" % (scen, status, want_status, body[:60]))

    async def keepalive(self, conn):
        t = time.monotonic()
        s, _, b = await self.roundtrip(*conn, req("GET", "/hello"))
        self.check("keepalive", s, b, 200, b"hello")
        self.st.lat("small", time.monotonic() - t)
        self.st.ok("keepalive")
        return True

    async def pipeline(self, conn):
        r, w = conn
        plan = [("/hello", b"hello")] * 12 + [("/work?n=20", str(sum_squares(20)).encode())] * 4
        random.shuffle(plan)
        w.write(b"".join(req("GET", t) for t, _ in plan))
        await w.drain()
        for t, want in plan:
            s, _, b = await asyncio.wait_for(read_response(r), DEADLINE)
            self.check("pipeline", s, b, 200, want)
        self.st.ok("pipeline", len(plan))
        return True

    async def large(self, conn):
        if random.random() < 0.5:
            n = random.randint(1, MAX_BODY)
            data = os.urandom(n)
            s, _, b = await self.roundtrip(*conn, req("POST", "/echo", data))
            self.check("large-echo", s, b, 200, data)
            self.st.inc("bytes.echo", n)
        else:
            k = random.randint(1, 1024)
            s, _, b = await self.roundtrip(*conn, req("GET", "/big?n=%d" % k))
            self.check("large-big", s, b, 200, BIG[:k * 1024])
            self.st.inc("bytes.big", k * 1024)
        self.st.ok("large")
        return True

    async def slow(self, conn):
        r, w = conn
        if random.random() < 0.5:
            data = req("GET", "/work?n=50")
            for i in range(0, len(data), 7):
                w.write(data[i:i + 7])
                await w.drain()
                await asyncio.sleep(0.02)
            s, _, b = await asyncio.wait_for(read_response(r), DEADLINE)
            self.check("slow-write", s, b, 200, str(sum_squares(50)).encode())
        else:
            w.write(req("GET", "/big?n=64"))
            await w.drain()
            head = await asyncio.wait_for(r.readuntil(b"\r\n\r\n"), DEADLINE)
            if not head.startswith(b"HTTP/1.1 200"):
                raise Bad("slow-read: %r" % head[:40])
            n = 0
            for ln in head.split(b"\r\n"):
                if ln.lower().startswith(b"content-length:"):
                    n = int(ln.split(b":")[1])
            got = bytearray()
            while len(got) < n:
                chunk = await asyncio.wait_for(r.read(min(2048, n - len(got))), DEADLINE)
                if not chunk:
                    raise Bad("slow-read: closed after %d of %d" % (len(got), n))
                got += chunk
                await asyncio.sleep(0.01)
            if bytes(got) != BIG[:64 * 1024]:
                raise Bad("slow-read: body differs")
        self.st.ok("slow")
        return True

    async def later(self, conn):
        s, _, b = await self.roundtrip(*conn, req("GET", "/later?n=100"))
        self.check("later", s, b, 200, str(sum_squares(100)).encode())
        self.st.ok("later")
        return True

    async def work(self, conn):
        s, _, b = await self.roundtrip(*conn, req("GET", "/work?n=300"))
        self.check("work", s, b, 200, str(sum_squares(300)).encode())
        self.st.ok("work")
        return True

    async def churn(self, conn):
        r, w = conn
        s, hs, b = await self.roundtrip(r, w, req("GET", "/hello", close=True))
        self.check("churn", s, b, 200, b"hello")
        rest = await asyncio.wait_for(r.read(1), DEADLINE)
        if rest:
            raise Bad("churn: bytes after a closing answer")
        self.st.ok("churn")
        return False

    async def expected(self, conn):
        r, w = conn
        k = random.randrange(5)
        if k == 0:
            s, _, b = await self.roundtrip(r, w, req("GET", "/trap"))
            self.check("trap", s, b, 500, None)
            self.st.inc("expected.trap")
            self.st.ok("expected")
            return True
        if k == 1:
            s, _, b = await self.roundtrip(r, w, req("GET", "/nope"))
            self.check("404", s, b, 404, None)
            self.st.ok("expected")
            return True
        if k == 2:
            s, _, b = await self.roundtrip(r, w, b"GET /hello HTTP/1.1\r\nHost soak\r\n\r\n")
            self.check("malformed", s, b, 400, None)
        elif k == 3:
            s, _, b = await self.roundtrip(r, w, b"POST /echo HTTP/1.1\r\nHost: soak\r\nContent-Length: 2000000\r\n\r\n")
            self.check("oversize", s, b, 413, None)
        else:
            w.write(b"POST /echo HTTP/1.1\r\nHost: soak\r\nContent-Length: 100000\r\n\r\n" + os.urandom(5000))
            await w.drain()
            w.transport.abort()
            self.st.ok("expected")
            return False
        rest = await asyncio.wait_for(r.read(1), DEADLINE)
        if rest:
            raise Bad("refusal: the connection stayed open")
        self.st.ok("expected")
        return False

    async def stall(self, conn):
        r, w = conn
        t = time.monotonic()
        w.write(b"GET /hello HTTP/1.1\r\nHost: soak\r\n")
        await w.drain()
        s, _, b = await asyncio.wait_for(read_response(r), 40)
        self.check("stall", s, b, 408, None)
        if time.monotonic() - t < 9:
            raise Bad("stall: 408 after %.1f s" % (time.monotonic() - t))
        self.st.ok("stall")
        return False

    def tasks(self):
        w = []
        w += [self.worker("keepalive", 0.010, self.keepalive) for _ in range(16)]
        w += [self.worker("pipeline", 0.050, self.pipeline) for _ in range(4)]
        w += [self.worker("large", 0.200, self.large) for _ in range(2)]
        w += [self.worker("slow", 0.100, self.slow) for _ in range(4)]
        w += [self.worker("later", 0.020, self.later) for _ in range(4)]
        w += [self.worker("work", 0.020, self.work) for _ in range(4)]
        w += [self.worker("churn", 0.020, self.churn) for _ in range(4)]
        w += [self.worker("expected", 0.250, self.expected)]
        w += [self.worker("stall", 15.0, self.stall)]
        return w


# --- WebSocket -------------------------------------------------------------

class WsClosed(Exception):
    def __init__(self, code):
        self.code = code


class Ws:
    def __init__(self, r, w):
        self.r, self.w = r, w

    @staticmethod
    async def open(port):
        r, w = await asyncio.wait_for(asyncio.open_connection(HOST, port), DEADLINE)
        key = base64.b64encode(os.urandom(16)).decode()
        w.write(("GET /ws HTTP/1.1\r\nHost: soak\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % key).encode())
        await w.drain()
        head = await asyncio.wait_for(r.readuntil(b"\r\n\r\n"), DEADLINE)
        if not head.startswith(b"HTTP/1.1 101"):
            w.close()
            raise Bad("upgrade: %r" % head[:60])
        return Ws(r, w)

    def frame(self, op, payload, fin=True):
        return _ws_frame(op, payload, fin)

    async def send(self, op, payload):
        self.w.write(self.frame(op, payload))
        await self.w.drain()

    async def send_fragments(self, op, payload, parts):
        step = max(1, len(payload) // parts)
        pieces = [payload[i:i + step] for i in range(0, len(payload), step)] or [b""]
        for i, p in enumerate(pieces):
            self.w.write(self.frame(op if i == 0 else 0, p, fin=(i == len(pieces) - 1)))
        await self.w.drain()

    async def read_frame(self):
        h = await self.r.readexactly(2)
        fin, op, n = h[0] & 0x80, h[0] & 0x0F, h[1] & 0x7F
        if h[1] & 0x80:
            raise Bad("a masked frame from the server")
        if n == 126:
            n = struct.unpack("!H", await self.r.readexactly(2))[0]
        elif n == 127:
            n = struct.unpack("!Q", await self.r.readexactly(8))[0]
        payload = await self.r.readexactly(n) if n else b""
        return fin, op, payload

    async def recv(self):
        """The next data message (op, payload); pings answered, pongs given back as op 10."""
        buf, first = b"", None
        while True:
            fin, op, payload = await self.read_frame()
            if op == 9:
                await self.send(10, payload)
                continue
            if op == 10:
                return 10, payload
            if op == 8:
                code = struct.unpack("!H", payload[:2])[0] if len(payload) >= 2 else 1005
                raise WsClosed(code)
            if op == 0:
                if first is None:
                    raise Bad("a continuation with no message")
                buf += payload
            else:
                first, buf = op, payload
            if fin:
                return first, buf

    async def close(self, code=1000):
        await self.send(8, struct.pack("!H", code))
        try:
            while True:
                await asyncio.wait_for(self.recv(), DEADLINE)
        except WsClosed as c:
            if c.code != code:
                raise Bad("close: the server answered %d" % c.code)
        rest = await asyncio.wait_for(self.r.read(1), DEADLINE)
        if rest:
            raise Bad("close: bytes after the close")
        self.w.close()


def _mask(payload, mask):
    n = len(payload)
    m = int.from_bytes((mask * (n // 4 + 1))[:n], "big")
    return (int.from_bytes(payload, "big") ^ m).to_bytes(n, "big")


def _frame_body(payload, mask):
    return _mask(payload, mask) if payload else b""



def _ws_frame(op, payload, fin):
    b0 = (0x80 if fin else 0) | op
    n = len(payload)
    if n < 126:
        h = struct.pack("!BB", b0, 0x80 | n)
    elif n < 65536:
        h = struct.pack("!BBH", b0, 0x80 | 126, n)
    else:
        h = struct.pack("!BBQ", b0, 0x80 | 127, n)
    mask = os.urandom(4)
    return h + mask + _frame_body(payload, mask)


def random_text(n):
    return base64.b64encode(os.urandom(n))[:n]


class WsLoad:
    def __init__(self, st, port, stop, scale):
        self.st, self.port, self.stop, self.scale = st, port, stop, scale

    async def worker(self, scen, interval, body, persistent=True):
        p = Pacer(interval, self.scale)
        conn = None
        while not self.stop.is_set():
            await p.wait()
            if self.stop.is_set():
                break
            try:
                if conn is None:
                    conn = await Ws.open(self.port)
                keep = await body(conn)
                if not keep or not persistent:
                    conn = None
            except (Bad, WsClosed, OSError, asyncio.TimeoutError, asyncio.IncompleteReadError, ValueError) as e:
                self.st.fail(scen, "%s: %r" % (type(e).__name__, getattr(e, "code", e)))
                if conn is not None:
                    conn.w.close()
                conn = None
        if conn is not None:
            try:
                await conn.close()
            except (Bad, WsClosed, OSError, asyncio.TimeoutError, asyncio.IncompleteReadError) as e:
                self.st.fail(scen, "final close: %r" % (e,))

    async def echo_one(self, conn, op, payload, scen):
        await conn.send(op, payload)
        while True:
            rop, got = await asyncio.wait_for(conn.recv(), DEADLINE)
            if rop != 10:
                break
        if rop != op or got != payload:
            raise Bad("%s: echo differs (op %d/%d, %d/%d bytes)" % (scen, rop, op, len(got), len(payload)))

    async def echo(self, conn):
        x = random.random()
        t = time.monotonic()
        if x < 0.90:
            await self.echo_one(conn, 1, random_text(random.randint(1, 2048)), "echo")
            self.st.lat("small", time.monotonic() - t)
        elif x < 0.99:
            await self.echo_one(conn, 2, os.urandom(random.randint(2048, 65536)), "echo")
        else:
            n = random.randint(262144, MAX_MESSAGE)
            await self.echo_one(conn, 2, os.urandom(n), "echo")
            self.st.inc("bytes.large", n)
        self.st.ok("echo")
        return True

    async def churn(self, conn):
        for _ in range(random.randint(1, 3)):
            await self.echo_one(conn, 1, random_text(random.randint(1, 200)), "churn")
        await conn.close()
        self.st.ok("churn")
        return False

    async def drop(self, conn):
        await self.echo_one(conn, 1, b"drop", "drop")
        conn.w.transport.abort()
        self.st.ok("drop")
        return False

    async def frag(self, conn):
        payload = random_text(random.randint(3, 6000))
        await conn.send_fragments(1, payload, 3)
        rop, got = await asyncio.wait_for(conn.recv(), DEADLINE)
        if rop != 1 or got != payload:
            raise Bad("frag: echo differs")
        self.st.ok("frag")
        return True

    async def ping(self, conn):
        payload = os.urandom(8)
        await conn.send(9, payload)
        rop, got = await asyncio.wait_for(conn.recv(), DEADLINE)
        if rop != 10 or got != payload:
            raise Bad("ping: no matching pong")
        self.st.ok("ping")
        return True

    async def oversize(self, conn):
        await conn.send(2, os.urandom(MAX_MESSAGE + 1))
        try:
            while True:
                await asyncio.wait_for(conn.recv(), DEADLINE)
        except WsClosed as c:
            if c.code != 1009:
                raise Bad("oversize: closed %d, not 1009" % c.code)
        conn.w.close()
        self.st.ok("oversize")
        return False

    def tasks(self):
        w = []
        w += [self.worker("echo", 0.010, self.echo) for _ in range(16)]
        w += [self.worker("churn", 0.050, self.churn) for _ in range(4)]
        w += [self.worker("drop", 0.200, self.drop)]
        w += [self.worker("frag", 0.050, self.frag) for _ in range(2)]
        w += [self.worker("ping", 1.0, self.ping)]
        w += [self.worker("oversize", 10.0, self.oversize)]
        return w


async def ws_open_count(port):
    r, w = await asyncio.wait_for(asyncio.open_connection(HOST, port), DEADLINE)
    w.write(req("GET", "/wsopen", close=True))
    await w.drain()
    s, _, b = await asyncio.wait_for(read_response(r), DEADLINE)
    w.close()
    return int(b) if s == 200 else -1


async def main():
    kind, port, minutes, state = sys.argv[1], int(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
    seed = int(time.time())
    scale = 1.0
    a = sys.argv[5:]
    while a:
        if a[0] == "--seed":
            seed = int(a[1])
        elif a[0] == "--scale":
            scale = float(a[1])
        a = a[2:]
    random.seed(seed)
    st = State(state)
    st.extra["seed"] = seed
    stop = asyncio.Event()
    load = Http(st, port, stop, scale) if kind == "http" else WsLoad(st, port, stop, scale)
    workers = [asyncio.ensure_future(t) for t in load.tasks()]

    async def writer():
        while not stop.is_set():
            st.write()
            await asyncio.sleep(1)
    wr = asyncio.ensure_future(writer())
    await asyncio.sleep(minutes * 60)
    stop.set()
    done, pending = await asyncio.wait(workers, timeout=45)
    for t in pending:
        t.cancel()
        st.fail("shutdown", "a worker still busy 45 s after the stop")
    await wr
    await asyncio.sleep(5)
    n = -1
    for _ in range(30):
        try:
            n = await ws_open_count(port)
        except (OSError, asyncio.TimeoutError, Bad, asyncio.IncompleteReadError) as e:
            st.fail("wsopen", repr(e))
        if n == 0:
            break
        await asyncio.sleep(1)
    st.extra["wsopen_quiet"] = n
    if n != 0:
        st.fail("wsopen", "the server still holds %d WebSocket connections at rest" % n)
    # The rest reading: once the task pool's idle workers beyond its size
    # have retired (a minute idle), the server's full collection that
    # returns the free pages, and its live heap's bytes (GET /__rest).
    await asyncio.sleep(REST_WAIT)
    live, cb = -1, -1
    try:
        r, w = await asyncio.wait_for(asyncio.open_connection(HOST, port), DEADLINE)
        w.write(req("GET", "/__rest", close=True))
        await w.drain()
        s, _, b = await asyncio.wait_for(read_response(r), 120)
        w.close()
        live, cb = (int(x) for x in b.split()) if s == 200 else (-1, -1)
    except (OSError, asyncio.TimeoutError, Bad, asyncio.IncompleteReadError, ValueError) as e:
        st.fail("rest", repr(e))
    st.extra["live_quiet"] = live
    st.extra["c_quiet"] = cb
    st.write(done=True)


if __name__ == "__main__":
    asyncio.run(main())
