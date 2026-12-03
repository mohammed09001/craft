"""Second, independent exact check of the triangle oracle in native/tests/tst_triangle_oracle.cpp.

Reproduces the test's pseudo-random pairs of integer triangles (the same generator), decides in exact rational arithmetic (fractions) whether the two CLOSED triangles
have a point in common, with different code from the C++ oracle (a segment against a triangle, by barycentric tests; segments in one plane in two dimensions), and
compares with the verdicts the test dumped (CRAFT_ORACLE_DUMP=<file>).

    set CRAFT_ORACLE_DUMP=dump.txt && tst_triangle_oracle.exe && python triangle_oracle_crosscheck.py dump.txt
"""
import sys
from fractions import Fraction as F

MASK = (1 << 64) - 1
state = 0x9E3779B97F4A7C15


def next32():
    global state
    state = (state * 6364136223846793005 + 1442695040888963407) & MASK
    return (state >> 33) & 0xFFFFFFFF


def rng(n):
    return next32() % n


def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def degenerate(t):
    return cross(sub(t[1], t[0]), sub(t[2], t[0])) == (0, 0, 0)


def point_in_triangle(x, t):
    """x lies in the plane of t: is it in the closed triangle?  (all three edge half-plane tests, against the normal)"""
    n = cross(sub(t[1], t[0]), sub(t[2], t[0]))
    for i in range(3):
        a, b = t[i], t[(i + 1) % 3]
        c = cross(sub(b, a), tuple(x[k] - a[k] for k in range(3)))
        if dot(c, n) < 0:
            return False
    return True


def segments_meet_2d(p, q, r, s, axes):
    """closed segments pq and rs in one plane, dropping the coordinate not in axes: exact"""
    i, j = axes
    P, Q, R, S = [(v[i], v[j]) for v in (p, q, r, s)]
    def orient(a, b, c): return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
    def on(a, b, c): return min(a[0], b[0]) <= c[0] <= max(a[0], b[0]) and min(a[1], b[1]) <= c[1] <= max(a[1], b[1])
    o1, o2, o3, o4 = orient(P, Q, R), orient(P, Q, S), orient(R, S, P), orient(R, S, Q)
    if ((o1 > 0 and o2 < 0) or (o1 < 0 and o2 > 0)) and ((o3 > 0 and o4 < 0) or (o3 < 0 and o4 > 0)): return True
    if o1 == 0 and on(P, Q, R): return True
    if o2 == 0 and on(P, Q, S): return True
    if o3 == 0 and on(R, S, P): return True
    if o4 == 0 and on(R, S, Q): return True
    return False


def segment_meets_triangle(p, q, t):
    n = cross(sub(t[1], t[0]), sub(t[2], t[0]))
    sp, sq = dot(n, sub(p, t[0])), dot(n, sub(q, t[0]))
    if sp == 0 and sq == 0:  # the segment lies in the triangle's plane
        if point_in_triangle(p, t) or point_in_triangle(q, t): return True
        axes = {0: (1, 2), 1: (0, 2), 2: (0, 1)}[max(range(3), key=lambda k: abs(n[k]))]
        return any(segments_meet_2d(p, q, t[i], t[(i + 1) % 3], axes) for i in range(3))
    if (sp > 0 and sq > 0) or (sp < 0 and sq < 0): return False
    u = F(sp, sp - sq)
    x = tuple(F(p[k]) + u * (q[k] - p[k]) for k in range(3))
    return point_in_triangle(x, t)


def meet(a, b):
    return any(segment_meets_triangle(a[i], a[(i + 1) % 3], b) for i in range(3)) or any(segment_meets_triangle(b[i], b[(i + 1) % 3], a) for i in range(3))


def main(path):
    verdict = {}
    for line in open(path):
        i, v = line.split()
        verdict[int(i)] = int(v)
    pairs, wrong = 0, 0
    while pairs < 150000:
        a = [(rng(4), rng(4), rng(4)) for _ in range(3)]
        b = [(rng(4), rng(4), rng(4)) for _ in range(3)]
        if degenerate(a) or degenerate(b): continue
        pairs += 1
        mine = 1 if meet(a, b) else 0
        if verdict.get(pairs) != mine:
            wrong += 1
            if wrong <= 5: print('differs at pair', pairs, a, b, 'python', mine, 'oracle', verdict.get(pairs))
    print(pairs, 'pairs;', wrong, 'differences')
    return 1 if wrong else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
