#!/usr/bin/env python3
"""A DDE identification still succeeds while its telemetry reads return MOST 04/0C."""
import time
from test_diagd_routes import Car

class EngineReadCar(Car):
    def __init__(self):
        self.fail_session = None
        self.fail_tester = None
        super().__init__({0xfa:{0x12,0x40},0xf7:{0x12,0x40},0xf4:{0x40}})
    def serve(self,c):
        try:
            self.frame(c); self.frame(c)
            reg=b''.join(bytes([0,0,6,i]) for i in (0x36,0x37,0x62,0x63,0x92,0xa0,0xf2,0xf4,0xf7,0xfa))
            c.sendall(bytes([0,8,6,0xdb,0,1,0,2,0,4,3,4,0,12+len(reg),2,0xdb,0,0,2,0,10,1,12,0])+reg)
            tester=self.frame(c)[6]
            self.sessions.append(tester); generation=len(self.sessions)
            while True:
                r=self.frame(c); ecu,q=r[13],r[14:]
                self.log.append((tester,ecu,q.hex()))
                if (generation==self.fail_session or tester==self.fail_tester) and ecu==0x12 and q[:2]==b'\x2c\x10':
                    c.sendall(bytes([0,14,2,0xdb,0,0,6,tester,0,0x50,0x0f,0,4,0x0c]))
                    continue
                here=self.reach.get(tester,())
                a=bytes([q[0]+0x40])+q[1:2]+bytes([tester])
                for src in sorted(here) if ecu in (0xef,0xdf) else [ecu] if ecu in here else []:
                    c.sendall(bytes([0,14+len(a),2,0xdb,0,0,6,tester,0,0x50,0x0c,0,src,tester])+a)
        except OSError:
            pass
        c.close()

def main():
    car=EngineReadCar()
    try:
        assert 'rc=0' in car.ask('12','2C100005')
        car.fail_session=1
        assert 'rc=-1' in car.ask('12','2C100005')
        assert 'rc=0' in car.ask('12','1A80')
        assert 'rc=0' in car.ask('40','1A80')
        assert car.sessions==[0xfa], car.sessions
        time.sleep(2.7)
        assert 'rc=-1' in car.ask('12','2C100005')
        assert 'rc=0' in car.ask('12','2C100005'), 'data recovery failed'
        assert car.sessions==[0xfa,0xfa], car.sessions
        print('test_engine_recovery OK: DDE ID/body answers did not hide failed data; recovered with exactly one reopen.')
    finally:
        car.service.kill();car.service.wait()

if __name__=='__main__':main()
