#!/usr/bin/env python3
"""Generate assets/benchmark-cold-build.svg from the median cold-build times.

Data: median of 3 runs, 2026-12-01 (see benchmarks/README.md).
A None value means no median recorded; the chart shows the missing label
instead of a bar. Run from the repo root: python3 benchmarks/gen-benchmark-chart.py
"""
import sys
from pathlib import Path

# (label, laptop seconds, Termux seconds); None = no median recorded.
DATA = [
    ("hello", 10.6, 79.5),
    ("mod-5", 23.2, 147.3),
    ("mod-15", 48.7, 208.0),
    ("mod-25", 75.6, 386.4),
    ("mod-50", 140.0, None),
]
MISSING_LABEL = "TBD"

BASELINE_Y = 334.0
SCALE = 0.725  # px per second; 400 s reaches y=44.0
GREEN = "#2e7d32"
ORANGE = "#c2410c"


def f1(v):
    return f"{v:.1f}"


def bar(x, value, fill):
    h = round(value * SCALE, 1)
    y = round(BASELINE_Y - h, 1)
    return (
        f'<rect x="{f1(x)}" y="{f1(y)}" width="30" height="{f1(h)}" fill="{fill}"/>\n'
        f'<text x="{f1(x + 15)}" y="{f1(y - 5)}" font-size="11" fill="#222222" '
        f'text-anchor="middle">{f1(value)}</text>'
    )


def main():
    lines = []
    lines.append(
        '<svg xmlns="http://www.w3.org/2000/svg" width="680" height="380" '
        'viewBox="0 0 680 380" font-family="sans-serif" role="img" '
        'aria-label="Cold build time by workload: laptop vs Termux, median of 3 runs">'
    )
    lines.append('<rect width="680" height="380" fill="#ffffff"/>')
    lines.append(
        '<text x="48" y="20" font-size="15" font-weight="bold" fill="#222222">'
        "Cold build time by workload</text>"
    )
    lines.append(
        '<text x="48" y="36" font-size="11" fill="#666666">'
        "seconds, median of 3 runs, 2026-12-01</text>"
    )
    lines.append(
        f'<rect x="364" y="8" width="12" height="12" fill="{GREEN}"/>'
        '<text x="380" y="18" font-size="11" fill="#222222">Laptop (12 CPUs)</text>'
    )
    lines.append(
        f'<rect x="502" y="8" width="12" height="12" fill="{ORANGE}"/>'
        '<text x="518" y="18" font-size="11" fill="#222222">Termux, Pixel 7 Pro (6 CPUs)</text>'
    )
    for grid in (0, 100, 200, 300, 400):
        gy = BASELINE_Y - grid * SCALE
        lines.append(
            f'<line x1="48" y1="{f1(gy)}" x2="664" y2="{f1(gy)}" '
            'stroke="#dddddd" stroke-width="1"/>'
        )
        lines.append(
            f'<text x="42" y="{f1(gy + 4)}" font-size="11" fill="#666666" '
            f'text-anchor="end">{grid}</text>'
        )
    lines.append(
        '<text x="14" y="189" font-size="11" fill="#666666" text-anchor="middle" '
        'transform="rotate(-90 14 189)">seconds</text>'
    )
    for i, (label, laptop, termux) in enumerate(DATA):
        center = 109.6 + i * 123.2
        lines.append(bar(center - 34, laptop, GREEN))
        if termux is None:
            tx = center + 4 + 15
            lines.append(
                f'<text x="{f1(tx)}" y="189" font-size="11" fill="#666666" '
                f'text-anchor="middle" transform="rotate(-90 {f1(tx)} 189)">'
                f"{MISSING_LABEL}</text>"
            )
        else:
            lines.append(bar(center + 4, termux, ORANGE))
        lines.append(
            f'<text x="{f1(center)}" y="352" font-size="12" fill="#222222" '
            f'text-anchor="middle">{label}</text>'
        )
    lines.append(
        '<line x1="48" y1="334" x2="664" y2="334" stroke="#222222" stroke-width="1"/>'
    )
    lines.append("</svg>")
    out = Path(__file__).resolve().parent.parent / "assets" / "benchmark-cold-build.svg"
    out.write_text("\n".join(lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
