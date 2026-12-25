#!/usr/bin/env python3
"""cfwdiagd against a fake MOIP server: one session, merged and stored answers, sequences kept
together, silence not repeated, clear empties the store, refused services never sent."""
import pathlib, socket, subprocess, sys, threading, time
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parents[2]
EXT = '.exe' if sys.platform == 'win32' else ''
OUT = ROOT / 'out/host'


class Car:
    """Registry with F7 and FA; ECU 12 answers after `delay` seconds."""

    def __init__(self, delay=0.15):
        self.delay, self.log, self.sessions, self.open = delay, [], [], 0
        self.times = []
        self.idents = 0
        self.count = 0
        self.fault = None; self.conn = None; self.owner_block = b""
        self.srv = socket.socket(); self.srv.bind(('127.0.0.1', 0)); self.srv.listen(8)
        self.port = self.srv.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        try:
            while True:
                c, _ = self.srv.accept(); c.settimeout(60)
                threading.Thread(target=self.serve, args=(c,), daemon=True).start()
        except OSError:
            pass

    @staticmethod
    def frame(c):
        b = b''
        while len(b) < 2 or len(b) < (b[0] << 8 | b[1]):
            x = c.recv((2 if len(b) < 2 else b[0] << 8 | b[1]) - len(b))
            if not x: raise OSError
            b += x
        return b

    def serve(self, c):
        try:
            self.frame(c); self.frame(c)
            reg = bytes([0, 0, 6, 0xf7, 0, 0, 6, 0xfa])
            c.sendall(bytes([0, 8, 6, 0xdb, 0, 1, 0, 2, 0, 4, 3, 4, 0, 12 + len(reg), 2, 0xdb, 0, 0, 2, 0, 10, 1, 12, 0]) + reg)
            tester = self.frame(c)[6]
            self.sessions.append(tester)
            while True:
                r = self.frame(c)
                ecu, q = r[13], r[14:]
                if q in (b'\x1a\x80', b'\x22\xf1\x50'):
                    a = bytes([q[0] + 0x40]) + q[1:] + b'\x01'
                else:
                    start = time.perf_counter()
                    self.times.append((start, start + self.delay))
                    self.log.append((ecu, q.hex()))
                    while time.perf_counter() < start + self.delay: time.sleep(0.001)
                    self.times[-1] = (start, time.perf_counter())
                    self.count += 1
                    a = bytes([q[0] + 0x40]) + q[1:3] + bytes([self.count])
                if ecu in (0xef, 0xdf):                        # everybody answers an identification
                    for src in (0x12, 0x40, 0x60):
                        b = a + bytes(30)
                        c.sendall(bytes([0, 14 + len(b), 2, 0xdb, 0, 0, 6, tester, 0, 0x50, 0x0c, 0, src, tester]) + b)
                    continue
                if ecu != 0x12: continue                       # nobody there
                if q[:2] == b'\x2c\x03': a = bytes([0x7f, 0x2c, 0x31])   # no block to clear
                if q == b'\x2c\x01\xf3\x03\x99\x99\x01\x01': a = bytes([0x7f, 0x2c, 0x31])   # refused define
                fault, self.fault = self.fault, None
                if q in (b'\x1a\x80', b'\x22\xf1\x50'): self.idents += 1; self.fault, fault = fault, None
                if fault == 'lost': continue
                if fault == 'most':
                    c.sendall(bytes([0, 13, 2, 0xdb, 0, 0, 6, tester, 0, 0x50, 0x0f, 0, 0x20])); continue
                if fault == 'closed': break
                if fault == 'late': time.sleep(0.5)
                n = 14 + len(a)
                c.sendall(bytes([0, n, 2, 0xdb, 0, 0, 6, tester, 0, 0x50, 0x0c, 0, ecu, tester]) + a)
        except OSError:
            pass
        c.close()


def main():
    fails = 0

    def check(ok, what, *info):
        nonlocal fails
        if not ok:
            fails += 1
            print('FAIL', what, *info)

    car = Car()
    s = socket.socket(); s.bind(('127.0.0.1', 0)); port = s.getsockname()[1]; s.close()
    exe = [str(OUT / ('cfwdiagd' + EXT)), '-p', str(car.port), '-l', str(port)]
    d = subprocess.Popen(exe)

    def ask(req, repeat=1, pause=0, age=0, timeout=1000, ecu='12', back=False, every=False, ready=False):
        p = subprocess.run([str(OUT / ('diagc_tool' + EXT)), *map(str, (port, repeat, pause, age, timeout)), ecu, req, *(['b'] if back else ['a'] if every else ['o'] if ready else [])],
                           capture_output=True, text=True, timeout=60)
        return p.stdout.splitlines()

    try:
        time.sleep(0.5)
        opened = ask('22F190', ready=True)[0]
        check(opened.startswith('rc=0 nrc=00 ') and 'FA' in opened and not car.log, 'connection only', opened)
        first = ask('22F190', age=5000)
        check(first == ['rc=0 nrc=00 cached=0 data=62F19001'], 'first read', first)
        check(car.sessions == [0xfa], 'own tester, one session', car.sessions)
        again = ask('22F190', age=5000)
        check(again == ['rc=0 nrc=00 cached=1 data=62F19001'], 'stored answer', again)
        check(ask('22F190') == ['rc=0 nrc=00 cached=0 data=62F19002'], 'age 0 asks the car')
        with ThreadPoolExecutor(12) as pool:
            before = len(car.log)
            got = [x[0] for x in pool.map(lambda _: ask('2C100005', repeat=10, pause=50, age=1000), range(8))]
            check(len(car.log) - before <= 3 and all(g.startswith('rc=0') for g in got),
                  '80 reads of one value', len(car.log) - before, got)
            before = len(car.log)
            seqs = ['2C03F303+2C01F30312340101+22F303', '2C03F303+2C01F30356780101+22F303', '22F195']
            list(pool.map(lambda q: ask(q, repeat=3), seqs))
            part = [q for _, q in car.log[before:]]
            for i, q in enumerate(part):
                if q == '2c03f303':
                    check(part[i + 1][:8] == '2c01f303' and part[i + 2] == '22f303', 'sequence not interrupted', part)
        # Priority and pace. `start` = when each request reached the car, `end` = when it answered.
        car.delay = 0.04
        def run(*what):
            at = len(car.log)
            with ThreadPoolExecutor(8) as pool:
                got = [f.result() for f in [pool.submit(ask, **w) for w in what]]
            check(all(x.startswith('rc=0') for g in got for x in g), 'answers', got)
            return [(q.upper(), *t) for (_, q), t in zip(car.log[at:], car.times[at:])]
        gaps = lambda r: [b[1] - a[2] for a, b in zip(r, r[1:])]
        r = run(dict(req='22F101', repeat=25))
        # The clock of Windows moves in steps of 16 ms: single pauses may look shorter.
        check(sum(gaps(r)) / len(gaps(r)) >= 0.008, 'pause between requests', gaps(r))
        r = run(dict(req='22F102', repeat=8, back=True))
        check(min(gaps(r)) >= 0.08, 'longer pause in background', gaps(r))
        # Six background apps that never stop asking, against one on the screen.
        r = run(dict(req='22F103', repeat=50), *[dict(req='22F1%02X' % i, repeat=6, back=True) for i in range(0x20, 0x26)])
        front = [i for i, x in enumerate(r) if x[0] == '22F103']
        between = [b - a - 1 for a, b in zip(front, front[1:])]
        check(max(between) <= 1, 'the screen waits for one request at most', between)
        check(sum(between) >= 6, 'background not starved', between)
        check(sum(between) * 2 <= len(front), 'the screen gets most of the time', between)
        # Several apps in background and one on the screen: nobody is lost.
        r = run(dict(req='22F106', repeat=30, age=0), *[dict(req='22F1%02X' % i, back=True) for i in range(0x10, 0x14)])
        check(len({x[0] for x in r}) == 5, 'every request sent', r)
        car.delay = 0.15
        before = len(car.log)
        ask('22F303', repeat=2, age=5000)
        check(len(car.log) == before, 'block defined by another client is not read')
        own = ask('2C03F303+2C01F30312340101+22F303', repeat=2)
        check(all(x.startswith('rc=0') and '62F303' in x for x in own), 'refused clear of the block tolerated', own)
        check([q for _, q in car.log[before:]] == ['2c03f303', '2c01f30312340101', '22f303'] * 2, 'whole sequence sent', car.log[before:])
        # A refused define or a lone clear must not claim block ownership.
        bad = ask('2C01F30399990101+22F303')
        check(bad == ['rc=1 nrc=31 cached=0 data=7F2C31'], 'refused define returns NRC 31', bad)
        before_bad = len(car.log)
        check(ask('22F303') == ['rc=1 nrc=31 cached=0 data=7F2231'] and len(car.log) == before_bad, 'refused define did not claim ownership')
        ask('2C03F303')
        before_bad = len(car.log)
        check(ask('22F303') == ['rc=1 nrc=31 cached=0 data=7F2231'] and len(car.log) == before_bad, 'clear did not claim ownership')
        # Missed replies: the session stays, and a late reply never answers the next read.
        sessions, idents = len(car.sessions), car.idents
        car.delay = 0.01
        for fault in ('lost', 'late'):
            car.fault = fault
            check(ask('2C100005', timeout=250)[0].startswith('rc=2'), fault)
            value = ask('2C100005', timeout=1500)[0]
            check(value == 'rc=0 nrc=00 cached=0 data=6C1000%02X' % car.count, 'own answer after ' + fault, value, car.count)
        car.fault = 'most'
        check('rc=-1 nrc=10' in ask('2C100005')[0], 'MOST error told')
        check(ask('2C100005')[0].startswith('rc=0'), 'goes on after a MOST error')
        check(len(car.sessions) == sessions, 'session kept', car.sessions)
        check(car.idents - idents == 3, 'one identification per missed reply', car.idents - idents)
        car.fault = 'closed'
        check('rc=-1 nrc=11' in ask('2C100005')[0], 'lost connection told')
        check(ask('2C100005', timeout=1500)[0].startswith('rc=0') and len(car.sessions) == sessions + 1, 'opened again')
        everyone = ask('1A80', every=True, ecu='EF', age=200, timeout=800)
        check(everyone == ['rc=3 ' + ' '.join(e + ':5A8001' + '00' * 21 for e in ('12', '40', '60'))], 'identify all', everyone)
        check(ask('22F190', every=True, ecu='DF', age=200) == ['rc=-1'], 'identify all sends identifications only')
        car.delay = 0.15
        before = len(car.log)
        check(ask('22F190', repeat=3, timeout=300, age=1, ecu='13') == ['rc=2 nrc=00 cached=%d data=' % c for c in (0, 1, 1)],
              'silence')
        check(len(car.log) - before == 1, 'silent ECU asked once')
        check(ask('22F190', repeat=2, timeout=300, ecu='13') == ['rc=2 nrc=00 cached=0 data='] * 2, 'a screen that wants a fresh value asks again')
        ask('22F190', age=5000)
        ask('14FFFFFF')
        check(ask('22F190', age=5000)[0].split()[2] == 'cached=0', 'clear empties the store')
        before = len(car.log)
        check(ask('2EF19000') == ['rc=-1 nrc=00 cached=0 data='], 'write refused by the client')
        raw = socket.create_connection(('127.0.0.1', port))
        raw.sendall(bytes([0, 18]) + b'CQ\x01\x12\x01' + bytes(4) + b'\x03\xe8' + b'\x04\x2e\xf1\x90\x00')
        raw.settimeout(5)
        check(raw.recv(16) == b'', 'write refused by the service'); raw.close()
        check(len(car.log) == before, 'refused request not sent')
        check(subprocess.run(exe, timeout=10).returncode == 2, 'second copy ends')
        check(d.poll() is None, 'service still running')
    finally:
        d.kill()
    p = str(port + 1)
    d = subprocess.Popen([exe[0], '-p', '1', '-l', p])         # nobody listens there
    try:
        time.sleep(0.3); port = p
        check(ask('22F190', ready=True)[0].startswith('rc=-1 nrc=81'), 'no connection told')
        check('rc=-1 nrc=81' in ask('22F190')[0], 'no connection told by a query')
    finally:
        d.kill()
    if not fails:
        print('test_diagd OK')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
