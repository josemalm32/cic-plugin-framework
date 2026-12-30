#!/usr/bin/env python3
"""Engine telemetry errors recur after the first reopen; other reads remain available."""
import time
from concurrent.futures import ThreadPoolExecutor
from test_engine_recovery import EngineReadCar

def run(cancel=False):
    car=EngineReadCar()
    try:
        assert 'data=6C10FA' in car.ask('12','2C100005')
        car.fail_tester=0xfa
        for i in range(3):
            assert 'rc=-1' in car.ask('12','2C100005')
        assert car.sessions==[0xfa], car.sessions
        for i in range(3):
            assert 'rc=-1' in car.ask('12','2C100005')
        assert car.sessions==[0xfa,0xfa], car.sessions
        assert 'rc=0' in car.ask('12','1A80')
        assert 'rc=0' in car.ask('40','1A80')
        if cancel:
            car.fail_tester=None
            assert 'data=6C10FA' in car.ask('12','2C100005')
        time.sleep(12.3)
        assert 'rc=0' in car.ask('12','1A80')
        assert 'data=6C10'+('FA' if cancel else 'F7') in car.ask('12','2C100005')
        assert car.sessions==([0xfa,0xfa] if cancel else [0xfa,0xfa,0xf7]), car.sessions
        for i in range(3):
            assert 'rc=0' in car.ask('12','2C100005')
        assert car.sessions==([0xfa,0xfa] if cancel else [0xfa,0xfa,0xf7]), car.sessions
        print('test_engine_route_recovery OK:', 'natural recovery cancels queued route search' if cancel else 'persistent 04/0C + other ECU replies + idle cooldown -> alternate route, stable data')
    finally:
        car.service.kill();car.service.wait()

if __name__=='__main__':
    with ThreadPoolExecutor(2) as pool:
        list(pool.map(run,[False,True]))
