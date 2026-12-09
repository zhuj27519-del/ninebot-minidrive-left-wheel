"""Read a 2 KiB STM32F103 flash dump beginning at 0x08021000."""
import argparse
from binascii import crc_hqx
from pathlib import Path
from struct import Struct
import sys


SLOT = Struct('<28H')
PAGE_BYTES = 2048
CHANNELS = ('PA6/ADC1', 'PA6/ADC2', 'PC4', 'PC5', 'PC1', 'PB6/7/8 霍尔码')
COMMIT = 0xA55A


def decode_page(page):
    if len(page) != PAGE_BYTES:
        raise ValueError(f'需要从 0x08021000 读满 2048 字节，收到 {len(page)} 字节')
    records, interrupted = [], []
    seen_blank = False
    count = PAGE_BYTES // SLOT.size
    if any(x != 0xff for x in page[count * SLOT.size:]):
        raise ValueError('页尾含其它数据')
    for slot, offset in enumerate(range(0, count * SLOT.size, SLOT.size)):
        data = page[offset:offset + SLOT.size]
        w = SLOT.unpack(data)
        if all(v == 0xffff for v in w):
            seen_blank = True
            continue
        if seen_blank:
            raise ValueError(f'槽 {slot} 前存在空洞')
        for i, expected in enumerate((0x7fff, 0x324c, slot, 1)):
            if w[i] != expected:
                if i and (w[i] & expected) == expected and all(v == 0xffff for v in w[i+1:]):
                    interrupted.append(slot)
                    break
                raise ValueError(f'槽 {slot} 的标记或版本不符')
        else:
            if w[27] == 0xffff:
                interrupted.append(slot)
                continue
            if (w[27] & COMMIT) != COMMIT or w[26] != crc_hqx(data[:52], 0xffff):
                raise ValueError(f'槽 {slot} 的提交标记或 CRC 损坏')
            if w[27] != COMMIT:
                interrupted.append(slot)
                continue
            flags, samples = w[4] | (w[5] << 16), w[6] | (w[7] << 16)
            channels = list(zip(w[14:20], w[8:14], w[20:26]))  # min, mean, max
            if not samples or any(not 0 <= low <= avg <= high <= limit
                                  for (low, avg, high), limit in zip(channels, (4095,)*5 + (7,))):
                raise ValueError(f'槽 {slot} 的采样数或通道范围异常')
            records.append((slot, flags, samples, channels))
    return records, interrupted


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('dump', type=Path)
    args = parser.parse_args()
    try:
        records, interrupted = decode_page(args.dump.read_bytes())
    except (OSError, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 2
    if interrupted:
        print('未提交的槽', *interrupted)
    if not records:
        print('无有效记录。')
        return 1
    for slot, flags, samples, channels in records:
        print(f'槽 {slot}，采样 {samples} 次，标志 0x{flags:08X}')
        print('通道             最小 / 平均 / 最大')
        names = ('Motor2 fault', 'Motor1 fault', '|input 1|', '|input 2|',
                 'bus ADC', 'Motor2 Hall') if flags >> 24 == 0xd2 else CHANNELS
        if flags >> 24 == 0xd3:
            names=('drive ms','Hall edges','PC4','PC5','bus ADC','Motor2 Hall')
        for name, (low, avg, high) in zip(names, channels):
            print(f'{name:<15} {low:4d} / {avg:4d} / {high:4d}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
