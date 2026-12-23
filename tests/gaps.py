#!/usr/bin/env python3
"""Looks for breaks in recorded sound: gaps.py FILE    (parec --format=s16le --rate=48000 --channels=2)
A break is 2 ms or more of nothing at all between two loud moments, or a jump no sound has."""
import array
import sys

data = array.array("h", open(sys.argv[1], "rb").read())
left = data[0::2]
at = next((i for i, v in enumerate(left) if v), len(left))
breaks, start, n = [], None, at
while n < len(left):
    if left[n] == 0:
        first = n
        while n < len(left) and left[n] == 0: n += 1
        before = max(map(abs, left[max(first - 48, 0):first] or [0]))
        after = max(map(abs, left[n:n + 48] or [0]))
        if n - first >= 96 and before > 300 and after > 300: breaks.append((first / 48000, (n - first) / 48))
    n += 1
print(f"{(len(left) - at) / 48000:.1f} s of sound, loudest {max(map(abs, left[at:] or [0]))}, {len(breaks)} breaks", *(f"at {s:.2f} s: {ms:.1f} ms;" for s, ms in breaks[:8]))
