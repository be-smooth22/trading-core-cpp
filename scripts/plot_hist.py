#!/usr/bin/env python3
"""Dependency-free SVG plot of the per-order latency histograms (log-x, log-y)."""
import csv, math, sys

def load(path):
    rows = [(int(a), int(b)) for a, b in csv.reader(open(path)) if a != "lower_ns"]
    return [(max(x, 1), c) for x, c in rows]

def pct(rows, p):
    total = sum(c for _, c in rows); target = math.ceil(p / 100 * total); acc = 0
    for x, c in rows:
        acc += c
        if acc >= target: return x
    return rows[-1][0]

def main(per_op, block, out):
    series = [("per-order (41.67 ns clock ticks)", load(per_op), "#1f77b4"), ("block-16 average", load(block), "#d62728")]
    W, H, L, B = 900, 420, 70, 50
    xs = [x for _, r, _ in series for x, _ in r]; ys = [c for _, r, _ in series for _, c in r]
    xmin, xmax = 1, max(xs); ymax = max(ys)
    def X(v): return L + (math.log10(v) - math.log10(xmin)) / (math.log10(xmax) - math.log10(xmin)) * (W - L - 20)
    def Y(c): return H - B - (math.log10(max(c, 1)) / math.log10(ymax)) * (H - B - 30)
    o = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" font-family="Helvetica,Arial" font-size="12">',
         f'<rect width="{W}" height="{H}" fill="white"/>',
         f'<text x="{W/2}" y="18" text-anchor="middle" font-size="14">Matching engine per-order latency, 10M orders (Apple M5 Pro, single thread)</text>']
    for d in range(0, 7):
        v = 10 ** d
        if v > xmax: break
        o.append(f'<line x1="{X(v):.1f}" y1="{H-B}" x2="{X(v):.1f}" y2="30" stroke="#eee"/><text x="{X(v):.1f}" y="{H-B+15}" text-anchor="middle">{v} ns</text>')
    for d in range(0, 8):
        c = 10 ** d
        if c > ymax: break
        o.append(f'<line x1="{L}" y1="{Y(c):.1f}" x2="{W-20}" y2="{Y(c):.1f}" stroke="#eee"/><text x="{L-5}" y="{Y(c)+4:.1f}" text-anchor="end">1e{d}</text>')
    o.append(f'<text x="{W/2}" y="{H-8}" text-anchor="middle">latency (ns, log)</text>')
    o.append(f'<text transform="translate(14,{H/2}) rotate(-90)" text-anchor="middle">orders (log)</text>')
    for i, (name, rows, color) in enumerate(series):
        pts = " ".join(f"{X(x):.1f},{Y(c):.1f}" for x, c in rows)
        o.append(f'<polyline points="{pts}" fill="none" stroke="{color}" stroke-width="1.5"/>')
        p50, p99, p999 = pct(rows, 50), pct(rows, 99), pct(rows, 99.9)
        p50s = "&lt;42 ns (below one clock tick)" if p50 <= 1 else f"{p50} ns"
        o.append(f'<text x="{L+10}" y="{45+i*16}" fill="{color}">{name}: p50 {p50s}, p99 {p99} ns, p99.9 {p999} ns</text>')
        for p, v in (("p99", p99), ("p99.9", p999)):
            o.append(f'<line x1="{X(v):.1f}" y1="30" x2="{X(v):.1f}" y2="{H-B}" stroke="{color}" stroke-dasharray="3,3" opacity="0.6"/>')
    o.append("</svg>")
    open(out, "w").write("\n".join(o))
    print("wrote", out)

if __name__ == "__main__":
    main(*sys.argv[1:4])
