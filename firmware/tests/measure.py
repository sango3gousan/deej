"""Offline estimates from battery-side traces and constant-frame-rate video."""
import argparse
import csv
import math
from fractions import Fraction
from pathlib import Path


def rows(path, header):
    with path.open(encoding="utf-8-sig", newline="") as f:
        reader = csv.reader(f, strict=True)
        if next(reader, []) != header.split(","):
            raise ValueError(f"{path}: expected {header}")
        for row in reader:
            if len(row) != len(header.split(",")):
                raise ValueError(f"{path}:{reader.line_num}: missing/extra fields")
            yield row


def trace(path):
    # Trapezoidal integration, constant memory even for long captures.
    start = prev = None
    area = peak = gap = 0.0
    for t, i in rows(path, "seconds,mA"):
        t, i = float(t), float(i)
        if not math.isfinite(t) or not math.isfinite(i) or i < 0:
            raise ValueError(f"{path}: invalid time or discharge current")
        if prev is None:
            start = t
        else:
            dt = t - prev
            if dt <= 0:
                raise ValueError(f"{path}: timestamps must increase")
            area += dt * (last + i) / 2
            gap = max(gap, dt)
        prev, last = t, i
        peak = max(peak, i)
    if not area or not math.isfinite(area):
        raise ValueError(f"{path}: need at least two samples and positive charge")
    return area / (prev - start), peak, prev - start, gap


def budget(means, active_minutes, usable):
    if not 0 <= active_minutes <= 960 or not 0 < usable <= 1:
        raise ValueError("expected 0..960 active minutes and 0 < usable <= 1")
    idle, active, offline = means
    hours = active_minutes / 60
    daily = idle * (16 - hours) + active * hours + offline * 8
    return daily, *(math.ceil(daily * days / usable) for days in (7, 30))


def latency(path):
    groups = {k: [] for k in ("idle-knob", "idle-switch", "active-knob", "active-switch")}
    for kind, fps, start, end in rows(path, "case,fps,start,end"):
        fps, start, end = Fraction(fps), int(start), int(end)
        if kind not in groups or fps <= 0 or start < 0 or end < start:
            raise ValueError(f"{path}: invalid latency observation")
        groups[kind].append((end - start, fps))
    for kind, samples in groups.items():
        if not samples:
            raise ValueError(f"{path}: missing {kind}")
        worst = max(n * 1000 / f for n, f in samples)
        upper = max((n + 1) * 1000 / f for n, f in samples)
        lower = max((n - 1) * 1000 / f for n, f in samples)
        status = "over" if lower > 500 else "within" if upper <= 500 else "recheck"
        yield kind, len(samples), float(worst), float(upper), status


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="mode", required=True)
    video = sub.add_parser("latency")
    video.add_argument("file", type=Path)
    power = sub.add_parser("power")
    power.add_argument("traces", nargs=3, type=Path, help="idle active offline (in order)")
    power.add_argument("--active-minutes", required=True, type=float)
    power.add_argument("--usable", required=True, type=float)
    try:
        a = p.parse_args()
        if a.mode == "latency":
            for case, n, worst, upper, status in list(latency(a.file)):
                print(f"{case} n={n} max={worst:.2f} ms upper={upper:.2f} ms {status}")
        else:
            readings = [trace(path) for path in a.traces]
            daily, week, month = budget([v[0] for v in readings], a.active_minutes, a.usable)
            for case, (avg, peak, duration, gap) in zip(("idle","active","offline"), readings):
                print(f"{case} mean={avg:.6g} mA peak={peak:g} mA span={duration:g} s max_gap={gap:g} s")
            print(f"Estimate: {daily:.6g} mAh/day, 7d >= {week} mAh, 30d >= {month} mAh")
    except (OSError, ValueError, csv.Error, ZeroDivisionError, OverflowError) as exc:
        p.error(str(exc))


if __name__ == "__main__":
    main()
