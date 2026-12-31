#!/usr/bin/env python3
"""cfwdiagd on a car where no tester reaches every ECU (E60 family: the engine answers F2 only, the body
ECUs F7/FA), with the ignition off at first, and on a car where FA reaches all of them."""
import pathlib, socket, subprocess, sys, threading, time
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parents[2]
EXT = '.exe' if sys.platform == 'win32' else ''
OUT = ROOT / 'out/host'


def free_port():
    s = socket.socket(); s.bind(('127.0.0.1', 0)); port = s.getsockname()[1]; s.close()
    return port


class Car:
    def __init__(self, reach):
        self.reach, self.sessions, self.log, self.broken, self.bounce, self.deaf_reads = reach, [], [], {}, 0, ()
        self.srv = socket.socket(); self.srv.bind(('127.0.0.1', 0)); self.srv.listen(8)
        threading.Thread(target=self.accept, daemon=True).start()
        self.port = free_port()
        self.service = subprocess.Popen([str(OUT / ('cfwdiagd' + EXT)), '-p', str(self.srv.getsockname()[1]), '-l', str(self.port)])
        time.sleep(0.5)

    def accept(self):
        try:
            while True:
                c, _ = self.srv.accept(); c.settimeout(90)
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
            reg = b''.join(bytes([0, 0, 6, i]) for i in (0x36, 0x37, 0x62, 0x63, 0x92, 0xa0, 0xf2, 0xf4, 0xf7, 0xfa))
            c.sendall(bytes([0, 8, 6, 0xdb, 0, 1, 0, 2, 0, 4, 3, 4, 0, 12 + len(reg), 2, 0xdb, 0, 0, 2, 0, 10, 1, 12, 0]) + reg)
            tester = self.frame(c)[6]
            self.sessions.append(tester)
            if self.broken.get(tester) not in ('dead', 'dead reads'): self.broken.pop(tester, None)
            while True:
                r = self.frame(c)
                ecu, q = r[13], r[14:]
                self.log.append((tester, ecu, q.hex()))
                how = self.broken.get(tester)
                if how and not (how in ('reads', 'dead reads') and q[:1] in (b'\x1a', b'\x22')):  # MOST error or nothing, until the session is opened again
                    if how != 'silent' and how != 'dead':
                        c.sendall(bytes([0, 14, 2, 0xdb, 0, 0, 6, tester, 0, 0x50, 0x0f, 0, 4, 0x0c]))
                    continue
                if ecu == 0x12 and q[:1] == b'\x2c' and len(self.sessions) in self.deaf_reads:
                    c.sendall(bytes([0, 14, 2, 0xdb, 0, 0, 6, tester, 0, 0x50, 0x0f, 0, 4, 0x0c]))
                    continue
                here = self.reach.get(tester, ())
                a = bytes([q[0] + 0x40]) + q[1:2] + bytes([tester])
                for src in sorted(here) if ecu in (0xef, 0xdf) else [ecu] if ecu in here else []:
                    c.sendall(bytes([0, 14 + len(a), 2, 0xdb, 0, 0, 6, tester, 0, 0x50, 0x0c, 0, src, tester]) + a)
                    if self.bounce: c.sendall(bytes([0, 14, 2, 0xdb, 0, 0, 6, tester, 0, 0x50, 0x0f, 0, 4, 0x0c]))
        except OSError:
            pass
        c.close()

    def ask(self, ecu, req, *kind, timeout=300):
        p = subprocess.run([str(OUT / ('diagc_tool' + EXT)), str(self.port), '1', '0', '300' if kind else '0', str(timeout), ecu, req, *kind],
                           capture_output=True, text=True, timeout=90)
        return p.stdout.strip()


def e60():
    car, bad = Car({0xfa: {0x40, 0x60}, 0xf7: {0x40, 0x60}, 0xf4: {0x40}, 0xf2: {0x12, 0x18}}), []
    try:
        start = time.time()
        r = car.ask('12', '1A80')
        if 'data=5A80F2' not in r or time.time() - start > 12: bad.append(('engine', r, time.time() - start))
        if car.sessions != [0xfa, 0xf2]: bad.append(('sessions', car.sessions))
        r = car.ask('40', '1A80')
        if 'data=5A80FA' not in r: bad.append(('body ECU', r))
        if not car.ask('60', '14FFFF').startswith('rc=2') or (0xfa, 0x60, '14ffff') in car.log:
            bad.append(('clear sent through a second tester', car.log[-3:]))
        r = car.ask('EF', '1A80', 'a', timeout=500)
        if [x[:2] for x in r.split()[1:]] != ['12', '18', '40', '60']: bad.append(('identify all', r))
        if 'rc=0' not in car.ask('60', '14FFFF') or car.log[-1] != (0xfa, 0x60, '14ffff'): bad.append(('clear', car.log[-1]))
        if car.sessions != [0xfa, 0xf2, 0xfa]: bad.append(('two sessions kept', car.sessions))
    finally:
        car.service.kill()
    return bad


def ignition():
    car, bad = Car({0xfa: {0x40}, 0xf7: {0x40}, 0xf4: {0x40}, 0xf2: set()}), []
    try:
        if 'rc=0' not in car.ask('40', '1A80'): bad.append('body ECU with the ignition off')
        if 'rc=2' not in car.ask('12', '1A80'): bad.append('engine with the ignition off')
        car.reach[0xf2] = {0x12}
        end = time.time() + 45
        while 'data=5A80F2' not in car.ask('12', '1A80'):
            if time.time() > end: bad.append(('engine not found again', car.sessions)); break
            time.sleep(2)
    finally:
        car.service.kill()
    return bad


def e90():
    car, bad = Car({0xfa: {0x12, 0x40}, 0xf7: {0x12, 0x40}, 0xf4: {0x40}}), []
    try:
        if 'data=5A80FA' not in car.ask('12', '1A80') or 'data=5A80FA' not in car.ask('40', '1A80'): bad.append('answers')
        car.ask('29', '1A80')
        if car.sessions != [0xfa]: bad.append(('one session', car.sessions))
    finally:
        car.service.kill()
    return bad


def broken():
    """The session answered and then gives only errors, or nothing: opened again, on the same tester first."""
    bad = []
    for how in ('most', 'silent'):
        car = Car({0xfa: {0x12, 0x40}, 0xf7: {0x12, 0x40}, 0xf4: {0x40}})
        try:
            if 'rc=0' not in car.ask('12', '1A80'): bad.append('first answer')
            car.broken[0xfa] = how
            end, asked = time.time() + 25, 0
            while 'data=5A80FA' not in car.ask('12', '1A80'):
                asked += 1
                if time.time() > end: bad.append((how, 'not recovered')); break
                time.sleep(0.8)
            if car.sessions != [0xfa, 0xfa] or asked < 5: bad.append((how, car.sessions, asked))
        finally:
            car.service.kill()
    car = Car({0xfa: {0x12, 0x40}, 0xf7: {0x12, 0x40}, 0xf4: {0x40}})      # and another tester if that one stays dead
    try:
        car.ask('12', '1A80')
        car.broken[0xfa] = 'dead'
        end = time.time() + 75
        while 'data=5A80F7' not in car.ask('12', '1A80'):
            if time.time() > end: bad.append(('new search', car.sessions)); break
            time.sleep(1)
    finally:
        car.service.kill()
    return bad


def reads():
    """The ECU still identifies itself, but every read of it fails: that must not pass for a recovery."""
    bad = []
    for how, want in (('reads', [0xfa, 0xfa]), ('dead reads', [0xfa, 0xfa, 0xf7])):
        car = Car({0xfa: {0x12, 0x40}, 0xf7: {0x12, 0x40}, 0xf4: {0x40}})
        try:
            car.ask('12', '1A80')
            if 'rc=0' not in car.ask('12', '2C100001'): bad.append('first read')
            car.broken[0xfa] = how
            end, turn = time.time() + 55, 0
            while 'rc=0' not in car.ask('12', '2C100001'):
                turn += 1
                if turn % 3 == 0: car.ask('12', '1A80')     # an app identifies the ECU again too
                if time.time() > end: bad.append((how, 'not recovered')); break
                time.sleep(0.5)
            if [t for i, t in enumerate(car.sessions) if i < 2 or t != car.sessions[i - 1]] != want: bad.append((how, car.sessions))
        finally:
            car.service.kill()
    return bad


def others():
    """The reads of the engine are lost while its identification and another ECU go on answering."""
    bad = []
    for dead, want in (((1,), [0xfa, 0xfa]), ((1, 2), [0xfa, 0xfa, 0xf7])):
        car = Car({0xfa: {0x12, 0x40}, 0xf7: {0x12, 0x40}, 0xf4: {0x40}})
        try:
            car.ask('12', '1A80')
            if 'rc=0' not in car.ask('12', '2C100001'): bad.append('first read')
            car.deaf_reads = dead
            end = time.time() + 60
            while 'rc=0' not in car.ask('12', '2C100001'):
                for ecu, q in (('12', '1A80'), ('40', '1A80'), ('40', '2101')):
                    if 'rc=0' not in car.ask(ecu, q): bad.append((dead, ecu, q))
                if time.time() > end: bad.append((dead, 'not recovered')); break
                time.sleep(0.5)
            if car.sessions != want: bad.append((dead, car.sessions))
        finally:
            car.service.kill()
    car = Car({0xfa: {0x12, 0x40}, 0xf7: {0x12, 0x40}, 0xf4: {0x40}})      # an ECU that never answered a read opens nothing
    try:
        car.ask('12', '1A80')
        for _ in range(20):
            car.ask('70', '2101'); car.ask('40', '2101')
        if car.sessions != [0xfa]: bad.append(('absent ECU', car.sessions))
    finally:
        car.service.kill()
    return bad


def bounced():
    """MOST error 04/0C after each good reply: it must not spoil the next request."""
    car, bad = Car({0xfa: {0x12, 0x40}, 0xf7: {0x12, 0x40}, 0xf4: {0x40}}), []
    try:
        car.ask('12', '1A80')
        car.bounce = 1
        for i in range(12):
            q = '1A80' if i % 4 == 3 else '2C1000%02X' % (i + 1)
            r = car.ask('12', q)
            if 'rc=0' not in r: bad.append((q, r))
        if car.sessions != [0xfa]: bad.append(('one session', car.sessions))
    finally:
        car.service.kill()
    return bad


def main():
    with ThreadPoolExecutor(7) as pool:
        jobs = {f.__name__: pool.submit(f) for f in (e60, ignition, e90, broken, reads, others, bounced)}
        bad = {n: j.result() for n, j in jobs.items() if j.result()}
    print('FAIL %s' % bad if bad else 'test_diagd_routes OK')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
