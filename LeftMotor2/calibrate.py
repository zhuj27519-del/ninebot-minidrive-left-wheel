"""读取指定零电流槽；可选 CSV 为每路拟合带符号的码/安培。

CSV 表头 pin,current_a,zero_adc,loaded_adc。每行的 zero_adc 和 loaded_adc
应来自同一次供电、相同采样时序。current_a 是对应支路的实测有符号电流。
"""
import argparse
import csv
import math
from pathlib import Path

from read_capture import decode_page


def report_zero(path, slots):
    records, _ = decode_page(path.read_bytes())
    by_slot = {s: channels for s, _, _, channels in records}
    if len(slots) != len(set(slots)) or any(s not in by_slot for s in slots):
        raise ValueError("零电流槽必须各不相同，且通过日志 CRC 校验")
    for pin, index in (("PC4", 2), ("PC5", 3)):
        means = []
        for slot in slots:
            low, mean, high = by_slot[slot][index]
            if low == 0 or high == 4095:
                raise ValueError(f"{pin} 槽 {slot} 的采样触及量程端点")
            means.append(mean)
            print(f"{pin} 槽 {slot} 零点 {mean} 码，窗口范围 {low}–{high}")
        if len(means)>1:
            print(f"{pin} 各槽零点均值相差 {max(means)-min(means)} 码")


def report_gain(path):
    groups = {"PC4": [], "PC5": []}
    with path.open(encoding="utf-8-sig", newline="") as f:
        reader = csv.DictReader(f)
        if set(reader.fieldnames or []) != {"pin","current_a","zero_adc","loaded_adc"}:
            raise ValueError("参考电流文件的表头应为 pin,current_a,zero_adc,loaded_adc")
        for line, row in enumerate(reader, 2):
            pin = row["pin"]
            current, zero, loaded = (float(row[k]) for k in ("current_a","zero_adc","loaded_adc"))
            if (pin not in groups or not math.isfinite(current) or current == 0 or
                    not (0 < zero < 4095 and 0 < loaded < 4095)):
                raise ValueError(f"第 {line} 行的引脚、电流或 ADC 值无效")
            groups[pin].append((current,loaded-zero))
    for pin, points in groups.items():
        if len({i for i,_ in points}) < 2:
            print(f"{pin} 增益待定，需要至少两个不同的已知非零支路电流")
            continue
        slopes = [delta/current for current, delta in points]
        if min(slopes)*max(slopes) <= 0:
            raise ValueError(f"{pin} 采样没有响应或响应方向不一致")
        gain = sum(i*d for i,d in points)/sum(i*i for i,_ in points)
        print(f"{pin} 拟合 {gain:+.2f} 码/A，逐点范围 {min(slopes):+.2f} 至 {max(slopes):+.2f} 码/A，"
              f"最大拟合残差 {max(abs(d-i*gain) for i,d in points):.1f} 码")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("dump", type=Path)
    p.add_argument("--zero-slots", nargs="+", type=int, required=True, help="已知无相电流的电池供电记录")
    p.add_argument("--reference", type=Path, help="独立测得的相电流与配对 ADC 记录 CSV")
    args = p.parse_args()
    try:
        report_zero(args.dump, args.zero_slots)
        if args.reference:
            report_gain(args.reference)
        else:
            print("增益待定：尚无已知支路电流。")
    except (ValueError, TypeError, OSError, csv.Error) as exc:
        p.exit(1,f"{exc}\n")
