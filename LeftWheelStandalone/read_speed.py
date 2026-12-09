"""Read the 2048-byte speed-test log at 0x0803e000."""
import argparse
from pathlib import Path
from struct import iter_unpack


def read_runs(page, pole_pairs=None):
    if len(page) != 2048:
        raise ValueError("expected a 2048-byte log page")
    runs = []
    for slot, w in enumerate(iter_unpack("<16H", page), 1):
        if w[:2] != (0x574c, 3) or w[15] != 0xa55a:
            continue
        peak, base = w[4] | (w[5] << 16), w[8] | (w[9] << 16)
        lines = [f"Slot {slot}: stop code {w[2]}, time from boot {w[3]/1000:.3f} s, "
                 f"highest PWM offset {w[11] >> 8}, bus ADC {w[6]}, PA6 chops {w[14]}"]
        for label, ticks in (("Reference", base), ("Peak", peak)):
            if ticks:
                hz = 64_000_000 / ticks
                speed = f", {60*hz/pole_pairs:.1f} wheel RPM" if pole_pairs else ""
                lines.append(f"{label}: {hz:.2f} electrical Hz{speed}")
            else:
                lines.append(f"{label}: no qualifying Hall cycle")
        if peak and base:
            lines.append(f"Peak vs reference: {(base/peak-1)*100:+.1f}%")
        runs.append("\n".join(lines))
    return runs


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dump", type=Path)
    parser.add_argument("--pole-pairs", type=int)
    args = parser.parse_args()
    if args.pole_pairs is not None and args.pole_pairs < 1:
        parser.error("--pole-pairs must be positive")
    print("\n\n".join(read_runs(args.dump.read_bytes(), args.pole_pairs)) or "No committed speed-test records.")
