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
        self.count = 0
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
                    self.log.append((ecu, q.hex()))
                    time.sleep(self.delay)
                    self.count += 1
                    a = bytes([q[0] + 0x40]) + q[1:3] + bytes([self.count])
                if ecu != 0x12: continue                       # nobody there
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

    def ask(req, repeat=1, pause=0, age=0, timeout=1000, ecu='12'):
        p = subprocess.run([str(OUT / ('diagc_tool' + EXT)), *map(str, (port, repeat, pause, age, timeout)), ecu, req],
                           capture_output=True, text=True, timeout=60)
        return p.stdout.splitlines()

    try:
        time.sleep(0.5)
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
        before = len(car.log)
        ask('22F303', repeat=2, age=5000)
        check(len(car.log) - before == 2, 'lone dynamic block is not stored')
        before = len(car.log)
        check(ask('22F190', repeat=3, timeout=300, ecu='13') == ['rc=2 nrc=00 cached=%d data=' % c for c in (0, 1, 1)],
              'silence')
        check(len(car.log) - before == 1, 'silent ECU asked once')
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
    if not fails:
        print('test_diagd OK')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main())
