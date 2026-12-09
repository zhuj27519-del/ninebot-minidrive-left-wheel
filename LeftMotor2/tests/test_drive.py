"""Build a synthetic profile in a temporary folder; execute only under Unicorn."""
import argparse
import csv
import json
import hashlib
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
from build import build, tool_dir, DEFAULT_IMAGE


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lib-dir",type=Path)
    parser.add_argument("--input",type=Path,default=DEFAULT_IMAGE)
    parser.add_argument("--profile",type=Path)
    parser.add_argument("--hand-start",action="store_true")
    parser.add_argument("--timed",action="store_true")
    parser.add_argument("--drive-log",action="store_true")
    parser.add_argument("--delay-seconds",type=int,choices=(5,10),default=5)
    parser.add_argument("--direct",action="store_true")
    args=parser.parse_args()
    if args.direct:
        args.timed=args.drive_log=True
    if args.lib_dir: sys.path.insert(0,str(args.lib_dir))
    from unicorn import Uc,UC_ARCH_ARM,UC_MODE_MCLASS,UC_MODE_THUMB
    from unicorn import arm_const as a
    p=dict(phase4_zero=2463,phase5_zero=2488,zero_tolerance=12,phase4_codes_per_amp=80,
           phase5_codes_per_amp=85,trip_milliamps=1000,min_bus_adc=2400,max_bus_adc=3150,
           input1_rest=400,input2_rest=400,input1_test=480,input2_test=400)
    if args.profile:
        p=json.loads(args.profile.read_text(encoding="utf8"))
    with TemporaryDirectory() as tmp:
        image=Path(tmp)/"synthetic.bin"
        _,_,syms=build(args.input,tool_dir(None),p,image,hand_start=args.hand_start,timed=args.timed,drive_log=args.drive_log,direct=args.direct,delay_seconds=args.delay_seconds)
        print("tested image SHA256",hashlib.sha256(image.read_bytes()).hexdigest())
        cpu=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS)
        cpu.ctl_set_cpu_model(a.UC_CPU_ARM_CORTEX_M3)
        for base,size in [(0x08000000,0x40000),(0x20000000,0xc000),(0x40000000,0x24000),
                          (0xe0001000,0x1000),(0xe000e000,0x2000)]:
            cpu.mem_map(base,size)
        cpu.mem_write(0x08000000,image.read_bytes())
        if args.drive_log:
            cpu.mem_map(0x1ffff000,0x1000)
            cpu.mem_write(0x1ffff7e0,struct.pack("<H",256))
            cpu.mem_write(0x08021000,b"\xff"*2048)
    # The synthetic output is removed before any CPU simulation.
    state=0x2000bf00
    ret=0x08009000
    def w(addr,value): cpu.mem_write(addr,struct.pack("<I",value))
    def r(addr): return int.from_bytes(cpu.mem_read(addr,4),"little")
    def call(key):
        cpu.reg_write(a.UC_ARM_REG_LR,ret|1)
        cpu.emu_start(syms[key]|1,ret,count=200000)
        assert cpu.reg_read(a.UC_ARM_REG_PC)==ret,key
    def irq():
        nonlocal ticks
        ticks+=4000
        w(0xe0001004,ticks)
        call("left_sample_guard")
    def inputs(): 
        call("left_virtual_inputs")
        return tuple(int.from_bytes(cpu.mem_read(addr,2),"little") for addr in (0x20000148,0x20000156))
    def start():
        nonlocal ticks
        ticks=0
        call("left_reset_guard")
        w(0x40020000,2)
        w(0x40010c08,2<<6)
        w(0x2000036c,1)
        cpu.mem_write(0x20000810,struct.pack("<10H",2000,2000,0,0,p["phase4_zero"],p["phase5_zero"],2940,p["input1_rest"],0,p["input2_rest"]))
        assert r(state+4)==0 and inputs()==(p["input1_rest"],p["input2_rest"])
        for _ in range(3072): irq()
    ticks=0
    cpu.reg_write(a.UC_ARM_REG_SP,0x2000bef8)
    if args.timed:
        start()
        # Skip idle time, then provide more than two seconds of healthy samples.
        start_ticks=args.delay_seconds*64000000
        ticks=start_ticks-129000000
        while ticks<start_ticks:
            irq()
            assert not r(state+4)
        if args.direct:
            waiting=bytes(cpu.mem_read(state,256))
            w(0x2000036c,0)
            irq()
            assert not r(state+4) and not r(state+12)
            ticks=start_ticks+320000000
            irq()
            assert r(state+12)&0x400 and not r(state+4)
            cpu.mem_write(state,waiting)
            ticks=start_ticks
            w(0x2000036c,0)
            irq()
            w(0x2000036c,1)
            for _ in range(31999):
                irq()
                assert not r(state+4)
        elif args.drive_log:
            waiting=bytes(cpu.mem_read(state,256))
            for enable,hall,expected in ((0,2,0x500),(1,3,0x300)):
                w(0x2000036c,enable)
                w(0x40010c08,hall<<6)
                irq()
                assert r(state+12)==expected and not r(state+4)
                cpu.mem_write(state,waiting)
                ticks-=4000
            w(0x2000036c,1)
            w(0x40010c08,2<<6)
        irq()
        assert r(state+4)==1
        if args.direct:
            assert inputs()==(p["input1_rest"],p["input2_rest"])
        active=bytes(cpu.mem_read(state,256))
        trigger=ticks
        for case in ("timeout","fast","stalled","current","invalid"):
            cpu.mem_write(state,active)
            ticks=trigger
            w(0x40010c08,2<<6)
            w(0x40012c44,0x8430)
            if args.drive_log:
                # Emulate the flash key sequence unlocking CR.
                from unicorn import UC_HOOK_MEM_WRITE
                if case=="timeout":
                    cpu.hook_add(UC_HOOK_MEM_WRITE,lambda uc,access,addr,size,val,ctx:
                                 w(0x40022010,0) if val==0xcdef89ab else None,
                                 begin=0x40022004,end=0x40022007)
                w(0x40022010,0x80)
                w(0x4002200c,0)
                w(0x40021000,3)
            cpu.mem_write(0x20000818,struct.pack("<HH",p["phase4_zero"],p["phase5_zero"]))
            cpu.emu_start(0x0800498b,0x08004a5a,count=400)
            assert [r(0x40012c34+4*i) for i in range(3)]==[1008,992,1000]
            order=(3,1,5,4,6,2)
            for n in range(1,48001):
                if case=="current": cpu.mem_write(0x20000818,struct.pack("<H",p["phase4_zero"]+50))
                if case=="invalid": w(0x40010c08,0)
                if case=="fast" and n<=2: w(0x40010c08,order[n-1]<<6)
                if case=="timeout" and n%3200==0: w(0x40010c08,order[(n//3200-1)%6]<<6)
                irq()
                if not r(state+4): break
            assert n==dict(current=1,invalid=1,fast=2,stalled=6400,timeout=48000)[case],case
            assert not r(0x40012c44)&0x8000
            irq()
            assert not r(state+4)
        if args.drive_log:
            from read_capture import decode_page
            records,incomplete=decode_page(bytes(cpu.mem_read(0x08021000,2048)))
            assert not incomplete and len(records)==15
            assert all((flags>>16)==0xd307 for _,flags,_,_ in records[2::3])
            assert records[2][3][0][1]==3000
        print("PASS: delayed one-shot, TIM1 compare, 3 s cutoff, speed, stall, current and Hall trips")
        return
    with (ROOT/"tests/pb678_observed.csv").open(newline="") as f:
        trace=[int(row["pb6_pb7_pb8_lsb_first"]) for row in csv.DictReader(f)]
    assert len(trace)==228 and sum(x!=y for x,y in zip(trace,trace[1:]))==199
    for fault in ("current","rail","hall","voltage","stop","enable","lost","deadline"):
        start()
        w(state+8,0x4c454654)
        irq()
        if args.hand_start:
            assert r(state+4)==0
            for hall in (3,1,5,4,6,2):
                w(0x40010c08,hall<<6)
                irq()
                assert r(state+4)==0
            for _ in range(31999): irq()
            assert r(state+4)==0
            irq()
        assert r(state+4)==1 and inputs()==(p["input1_test"],p["input2_test"]),fault
        vectors={1:(-1,0,1),2:(1,-1,0),3:(0,-1,1),4:(0,1,-1),5:(-1,1,0),6:(1,0,-1)}
        for hall in (trace if fault=="current" else vectors):
            vec=vectors[hall]
            w(0x40010c08,hall<<6)
            if fault=="current":
                irq()
                assert r(state+4)==1
            for amplitude in (-128,-5,0,5,128):
                cpu.mem_write(0x200009b4,struct.pack("<3h",*(amplitude*x for x in vec)))
                # Run the compiled hook and original compare-register writes.
                cpu.emu_start(0x0800498b,0x08004a5a,count=400)
                assert cpu.reg_read(a.UC_ARM_REG_PC)==0x08004a5a
                assert [r(0x40012c34+i*4) for i in range(3)]==[
                    1000+(8 if args.hand_start else max(-16,min(16,amplitude)))*x for x in vec]
        w(0x40010c08,2<<6)
        cpu.reg_write(a.UC_ARM_REG_R3,0x40012c00)
        cpu.reg_write(a.UC_ARM_REG_R2,0x430)
        cpu.emu_start(0x08004a6d,0x08004796,count=40)
        assert r(0x40012c44)==0x8430
        if fault=="current": cpu.mem_write(0x20000818,struct.pack("<HH",2511,2538))
        if fault=="rail": cpu.mem_write(0x20000810,struct.pack("<H",4095))
        if fault=="hall": w(0x40010c08,0)
        if fault=="voltage": cpu.mem_write(0x2000081c,struct.pack("<H",1800))
        if fault=="enable": w(0x2000036c,0)
        if fault=="stop": w(state+8,0x53544f50)
        if fault=="lost": ticks+=20000
        if fault=="deadline":
            for _ in range(3999): irq()
        irq()
        assert not (r(0x40012c44)&0x8000) and r(state+4)==0 and r(state+12)!=0,fault
        w(state+8,0x4c454654)
        irq()
        assert r(state+4)==0 and inputs()==(p["input1_rest"],p["input2_rest"]),fault
    print("PASS: 228 recorded Hall samples, 199 transitions, 6 sectors x 5 signed levels through TIM1 CCR1/2/3; digital request, 8 latched stops.")


if __name__=="__main__": main()
