"""Decode V4 drive-validation records in the shared 2048-byte stop-log page."""
import argparse
from pathlib import Path
from struct import iter_unpack


def decode(page):
    if len(page) != 2048:
        raise ValueError("expected the 2048-byte page at 0x0803e000")
    for slot, words in enumerate(iter_unpack("<16H", page), 1):
        if words[:2] != (0x574c, 4) or words[15] != 0xa55a:
            continue
        yield (f"Slot {slot}, stop={words[2]}, uptime={words[3]/1000:.3f}s, "
               f"PA6 zero={words[4]}, chop frames={words[5]}")
        rates = []
        for index, level in enumerate((96, 112)):
            start = 6 + 4 * index
            lo, hi, minimum, maximum = words[start:start + 4]
            ticks = lo | (hi << 16)
            count = (words[14] >> (8 * index)) & 255
            hz = 64_000_000 / ticks if ticks and count else None
            rates.append(hz)
            speed = f"{hz:.3f} electrical Hz" if hz else "no full cycle"
            adc = f"{minimum}..{maximum}" if minimum <= maximum else "no samples"
            yield f"  {level}: {speed}, cycles={count}{'+' if count==255 else ''}, PA6={adc}"
        if all(rates):
            yield f"  speed change: {(rates[1]/rates[0]-1)*100:+.1f}%"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dump", type=Path)
    contents = parser.parse_args().dump.read_bytes()
    print("\n".join(decode(contents)) or "No committed V4 validation records.")
