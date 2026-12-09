"""Build a single-left-wheel derivative of one specific locally supplied image."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
BASE = 0x08000000
EXT = BASE + 0xb500
SHA = "3c38131246a82f5ef09f805d527ba5f54786707a097af86038b0994f3d514d3f"
DEFAULT_IMAGE = Path.home() / "Downloads" / "小米九号Min_Driv V1.B-免费版4档卡丁车固件.bin"


def branch(src, dst):
    delta = (dst & ~1) - (src + 4)
    if delta & 1 or not -(1 << 24) <= delta < (1 << 24):
        raise ValueError("unaligned or out-of-range Thumb branch")
    s, i1, i2 = (delta >> 24) & 1, (delta >> 23) & 1, (delta >> 22) & 1
    a = 0xf000 | s << 10 | ((delta >> 12) & 0x3ff)
    b = 0x9000 | (1 ^ i1 ^ s) << 13 | (1 ^ i2 ^ s) << 11 | ((delta >> 1) & 0x7ff)
    return struct.pack("<HH", a, b)


def profile_header(profile):
    if profile is None:
        return "#define COMMISSIONED 0\n"
    names = {"phase4_zero", "phase5_zero", "zero_tolerance", "phase4_codes_per_amp",
             "phase5_codes_per_amp", "trip_milliamps", "min_bus_adc", "max_bus_adc",
             "input1_rest", "input2_rest", "input1_test", "input2_test"}
    if set(profile) != names or any(type(x) is not int or x < 0 for x in profile.values()):
        raise ValueError("calibration fields must be the documented nonnegative integers")
    p = profile
    z4, z5, tol = p["phase4_zero"], p["phase5_zero"], p["zero_tolerance"]
    l4 = p["phase4_codes_per_amp"] * p["trip_milliamps"] // 1000
    l5 = p["phase5_codes_per_amp"] * p["trip_milliamps"] // 1000
    steps=[abs(p[f"input{i}_test"]-p[f"input{i}_rest"]) for i in (1,2)]
    if any(p[f"input{i}_{kind}"]>4095 for i in (1,2) for kind in ("rest","test")) or not 0<max(steps)<=128:
        raise ValueError("virtual pedal input must be a small nonzero step inside the ADC range")
    if not (1000 <= p["min_bus_adc"] < p["max_bus_adc"] < 4063 and
            0 < tol < min(l4,l5) and
            all(32 + limit + tol < zero < 4063 - limit - tol
                for zero,limit in ((z4,l4),(z5,l5)))):
        raise ValueError("calibration does not leave bidirectional sensing headroom")
    defines = dict(COMMISSIONED=1, ZERO4=z4, ZERO5=z5, ZERO_TOL=tol, LIMIT4=l4, LIMIT5=l5,
                   BUS_LOW=p["min_bus_adc"], BUS_HIGH=p["max_bus_adc"],
                   INPUT1_REST=p["input1_rest"], INPUT2_REST=p["input2_rest"],
                   INPUT1_TEST=p["input1_test"], INPUT2_TEST=p["input2_test"])
    return "".join(f"#define {name} {value}u\n" for name,value in defines.items())


def tool_dir(requested):
    if requested:
        return requested
    found = shutil.which("arm-none-eabi-gcc")
    if found:
        return Path(found).parent
    found = sorted(Path("C:/ST").glob("STM32CubeIDE*/STM32CubeIDE/plugins/*gnu-tools-for-stm32*/tools/bin"))
    if not found:
        raise ValueError("pass --tool-dir with the GNU Arm Embedded bin directory")
    return found[-1]


def compose(original, extension, symbols, commissioned):
    if hashlib.sha256(original).hexdigest() != SHA or len(original) != 46188:
        raise ValueError("the source image does not match the audited four-mode firmware")
    result = bytearray(original)
    def patch(offset, old_hex, new):
        old = bytes.fromhex(old_hex)
        if result[offset:offset+len(old)] != old or len(new) != len(old):
            raise ValueError(f"unexpected instruction at {BASE+offset:#010x}")
        result[offset:offset+len(old)] = new

    def redirect(offset, old_hex, sym):
        size = len(bytes.fromhex(old_hex))
        patch(offset,old_hex,branch(BASE+offset,symbols[sym])+b"\x00\xbf"*((size-4)//2))

    # Reserve the top 256 B of SRAM. Original .data/.bss end at 0x20000b80.
    struct.pack_into("<II",result,0,0x2000bf00,symbols["left_boot"]|1)
    for index in range(2,76):
        vector = struct.unpack_from("<I",original,4*index)[0]
        if 2 <= index <= 6 or vector==0x08009ce9:
            struct.pack_into("<I",result,4*index,symbols["left_exception"]|1)
    struct.pack_into("<I",result,0x6c,symbols["left_dma_irq"]|1)
    # HAL starts counters/CC channels as before, without enabling either bridge.
    patch(0x2b26,"41 f4 00 41",bytes.fromhex("21 f4 00 41"))
    patch(0x2be0,"42 f4 00 42",bytes.fromhex("22 f4 00 42"))
    patch(0x4a64,"42 f4 00 42",bytes.fromhex("22 f4 00 42"))
    if commissioned:
        redirect(0x4a6c,"42 f4 00 42","left_request")
        # Tail call from the original input reader; keep its source-selection
        # test and marshal values before all normal input plausibility checks.
        redirect(0x62b2,"05 4b 05 4a","left_virtual_inputs")
    else:
        patch(0x4a6c,"42 f4 00 42",bytes.fromhex("22 f4 00 42"))
    redirect(0x498a,"21 4b b3 f9 00 10","left_limit_command")
    redirect(0x59b8,"41 f2 11 12","left_special_stop")
    redirect(0x5b7a,"43 f0 e0 63 43 f4 80 23","left_adc_remap")
    # BatV in 0.01 V, using the Ninebot 1.3.1 nominal scale.
    patch(0x519a,"41 f6 9c 00",bytes.fromhex("4f f0 0f 00")) # mov.w r0,#15
    patch(0x51c4,"4f f4 d5 63",bytes.fromhex("4f f0 08 03")) # mov.w r3,#8
    result.extend(b"\xff"*(EXT-BASE-len(result)))
    result.extend(extension)
    if len(result)>=0x20000:
        raise ValueError("extension would overlap reserved storage")
    return result


def build(original_path, tools, profile, out_path, check_only=False, hand_start=False, turn_edges=0, timed=False, observe=False, drive_log=False, direct=False, delay_seconds=5):
    if direct:
        timed=drive_log=True
    if delay_seconds not in (5, 10) or (delay_seconds != 5 and not timed):
        raise ValueError("select timed mode for a 10-second delay")
    if drive_log and (not timed or observe):
        raise ValueError("drive logging requires timed drive mode")
    if observe and not timed:
        raise ValueError("observation requires timed mode")
    if timed and (hand_start or turn_edges):
        raise ValueError('choose one start mode')
    if (timed or hand_start or turn_edges) and profile is None:
        raise ValueError("automatic modes require a commissioned current profile")
    if turn_edges and (hand_start or not 6<=turn_edges<=1530 or turn_edges%6):
        raise ValueError("specify the measured 6 x pole-pair count and only one start mode")
    original = original_path.read_bytes()
    if hashlib.sha256(original).hexdigest() != SHA:
        raise ValueError("unrecognized reference BIN")
    def exe(name):
        return str(tools/("arm-none-eabi-"+name+(".exe" if os.name=="nt" else "")))
    with tempfile.TemporaryDirectory(prefix="left_motor2_") as temp:
        folder = Path(temp)
        (folder/"board_profile.h").write_text(profile_header(profile)+f"\n#define START_DELAY_TICKS {delay_seconds * 64000000}u\n#define HAND_START {int(hand_start)}\n#define TURN_EDGES {turn_edges}\n#define TIMED {int(timed)}\n#define OBSERVE {int(observe)}\n#define DRIVE_LOG {int(drive_log)}\n#define DIRECT {int(direct)}\n",encoding="ascii")
        (folder/"extension.ld").write_text(
            f"ENTRY(left_boot)\nSECTIONS {{ . = {EXT:#x}; .text : {{ *(.text*) *(.rodata*) }} "
            ".data : { *(.data*) } .bss : { *(.bss*) *(COMMON) } "
            "ASSERT(SIZEOF(.data)==0 && SIZEOF(.bss)==0,\"extension RAM must be explicit\") "
            "/DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) } }\n",encoding="ascii")
        elf = folder/"ext.elf"
        subprocess.run([exe("gcc"),"-std=c11","-mcpu=cortex-m3","-mthumb","-Os","-g0",
                        "-Wall","-Wextra","-Werror","-ffreestanding","-fno-builtin",
                        "-fno-unwind-tables","-fno-asynchronous-unwind-tables","-nostdlib",
                        "-I",str(folder),str(HERE/"hooks.S"),str(HERE/"controller.c"),
                        "-T",str(folder/"extension.ld"),"-Wl,--build-id=none,-z,noexecstack","-o",str(elf)],check=True)
        listing=subprocess.check_output([exe("nm"),"-n",str(elf)],text=True)
        symbols={w[2]:int(w[0],16) for line in listing.splitlines()
                 if len(w:=line.split())==3 and w[1] in ("t","T")}
        ext=folder/"ext.bin"
        subprocess.run([exe("objcopy"),"-O","binary",str(elf),str(ext)],check=True)
        image=compose(original,ext.read_bytes(),symbols,profile is not None)
        if not check_only:
            out_path.write_bytes(image)
        return len(image),hashlib.sha256(image).hexdigest(),symbols


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--input",type=Path,default=DEFAULT_IMAGE)
    p.add_argument("--tool-dir",type=Path)
    p.add_argument("--calibration",type=Path,help="measured hardware profile for a one-shot live bench build")
    p.add_argument("--output",type=Path)
    p.add_argument("--timed",action="store_true",help="one timed start, 3 s maximum Motor2 drive")
    p.add_argument("--delay-seconds", type=int, choices=(5, 10), default=5, help="timed start delay from first ADC frame")
    p.add_argument("--direct",action="store_true",help="direct Hall-sector drive with neutral pedals and bounded readiness window")
    p.add_argument("--observe",action="store_true",help="log timed-mode readiness with both bridges disabled")
    p.add_argument("--drive-log",action="store_true",help="record timed drive outcome after outputs are off")
    p.add_argument("--hand-start",action="store_true",help="one Motor2 pulse after a hand turn and two seconds at rest")
    p.add_argument("--turn-edges",type=int,default=0,help="start after 30 seconds and cut drive after one measured mechanical turn")
    args=p.parse_args()
    data=None if args.calibration is None else json.loads(args.calibration.read_text(encoding="utf8"))
    if data is not None and (args.output is None or args.output.name=="left_motor2_preflight.bin"):
        p.error("a calibrated live candidate needs its own explicit --output file")
    output=args.output or HERE/"left_motor2_preflight.bin"
    if output.resolve()==args.input.resolve():
        p.error("choose a different output from the source BIN")
    size,digest,_=build(args.input,tool_dir(args.tool_dir),data,output,hand_start=args.hand_start,turn_edges=args.turn_edges,timed=args.timed,observe=args.observe,drive_log=args.drive_log,direct=args.direct,delay_seconds=args.delay_seconds)
    print(f"{size} bytes  SHA-256 {digest}")


if __name__=="__main__":
    main()
