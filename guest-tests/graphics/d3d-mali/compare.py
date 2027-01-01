"""Compare a result file with the reference. Prints one line per test.

  python compare.py reference.bin result.bin [--verbose]

A value is wrong if it differs by more than the tolerance stored with the test.
Wireframe tests store a limit for the share of wrong pixels instead of zero.
"""
import struct, sys


def load(path):
    data, offset, result = open(path, 'rb').read(), 0, {}
    while offset + 64 <= len(data):
        name, width, height, tolerance, share = struct.unpack_from('<48sIIff', data, offset)
        offset += 64
        count = width * height * 4
        if offset + count * 4 > len(data):
            break  # the test was stopped while writing
        result[name.split(b'\0')[0].decode()] = (width, height, tolerance, share, struct.unpack_from(f'<{count}f', data, offset))
        offset += count * 4
    return result


reference, result = load(sys.argv[1]), load(sys.argv[2])
failed = 0
for name, (width, height, tolerance, share, expected) in reference.items():
    if name not in result:
        print(f'MISSING {name}'); failed += 1; continue
    actual = result[name][4]
    wrong, worst, first = 0, 0.0, None
    for i in range(0, len(expected), 4):
        delta = 0.0
        for a, b in zip(expected[i:i + 4], actual[i:i + 4]):
            same = a == b or (a != a and b != b)
            scale = max(1.0, abs(a))
            delta = max(delta, 0.0 if same else (abs(a - b) / scale if a - b == a - b else float('inf')))
        worst = max(worst, delta)
        if delta > tolerance:
            wrong += 1
            first = first or (i // 4 % width, i // 4 // width, expected[i:i + 4], actual[i:i + 4])
    total = width * height
    ok = wrong <= share * total
    failed += not ok
    print(f'{"PASS" if ok else "FAIL"} {name:34} wrong {wrong:5}/{total:<5} max diff {worst:.5f} (limit {tolerance:.4f})')
    if first and (not ok or '--verbose' in sys.argv):
        x, y, e, a = first
        print(f'       first at {x},{y}: expected {" ".join(f"{v:.4f}" for v in e)}, got {" ".join(f"{v:.4f}" for v in a)}')
print(f'{len(reference) - failed} of {len(reference)} tests passed')
sys.exit(bool(failed))
