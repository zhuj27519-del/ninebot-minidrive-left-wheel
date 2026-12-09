"""Decode the 2048 bytes read from 0x0803D000."""
from binascii import crc_hqx
from pathlib import Path
from struct import unpack
import argparse


def decode(page):
    if len(page) != 2048:
        raise ValueError("expected a 2048-byte Hall log page")
    reports = []
    for slot in range(8):
        raw = page[256*slot:256*(slot+1)]
        if raw == b"\xff"*256:
            continue
        w = unpack("<128H", raw)
        if w[:2] != (0x484c, 1) or w[-1] != 0xa55a or crc_hqx(raw[:-4], 0xffff) != w[-2]:
            reports.append(f"Slot {slot+1}: incomplete or invalid record")
            continue
        n, first, at9900, last, changes, multi = w[2:8]
        counts = w[8:16]
        bus = str(w[19]) if w[19] != 65535 else "unavailable"
        if n != 15000 or sum(counts) != n or w[20] > 51:
            raise ValueError("invalid sample counts")
        events = [(0, first)] + [(w[24+2*i], w[25+2*i]) for i in range(w[20])]
        lines = [f"Run {slot+1}: {n} samples, 1 ms interval, code order PB8 PB7 PB6",
                 f"Initial {first:03b}, at 9.900 s {at9900:03b}, final {last:03b}, bus ADC at 9.900 s: {bus}"]
        for bit in range(3):
            high = sum(v for code, v in enumerate(counts) if code & (1<<bit))
            lines.append(f"PB{6+bit}: high {high}, low {n-high}, changes {w[16+bit]}")
        lines.append("Samples per code: " + "  ".join(f"{i:03b}={v}" for i,v in enumerate(counts)))
        lines.append(f"Changes {changes}, multiple bits changed between adjacent samples {multi}")
        lines.append(f"Initial state and first {w[20]} changes: " +
                     "  ".join(f"{ms}ms={code:03b}" for ms,code in events))
        reports.append("\n".join(lines))
    return "\n\n".join(reports) or "No saved runs."


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dump", type=Path)
    print(decode(parser.parse_args().dump.read_bytes()))
