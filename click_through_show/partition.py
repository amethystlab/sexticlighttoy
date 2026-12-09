#!/usr/bin/env python3
"""
Computes the cone partitions used by click_through_show.ino (the Arduino IDE ignores this file).

The cones of the fixture are the 20 vertices of a dodecahedron; the adjacency
below is fixture 2's `connections[]` table from fixture/globals.h.  The first
(purple) group contains the edge {0,1}.  We search for ordered partitions
G_0 (purple), G_1, ..., G_{k-1} (red) such that

  * each G_i is a connected subgraph,
  * G_i touches G_{i-1}  (each new color grows out of the previous one),
  * the not-yet-lit cones stay connected after each step,
  * mean graph distance from the purple edge is non-decreasing along the rainbow,
  * the red group contains the antipodal edge {16,17}.

Run:  python3 partition.py
It prints the CONE_GROUP arrays to paste into click_through_show.ino.  The 6-color table
is the valid 3+3+3+3+4+4 partition with the most cones in common with the
7-color table once the 7-table's second color is removed.  (Which color is
actually dropped doesn't matter: groups are by position in the rainbow.)
"""
import itertools

CONNECTIONS = [  # fixture 2
    (4, 1, 13), (0, 2, 11), (9, 1, 3), (7, 2, 4), (0, 5, 3),
    (14, 6, 4), (16, 7, 5), (8, 3, 6), (17, 9, 7), (10, 2, 8),
    (18, 11, 9), (12, 1, 10), (19, 13, 11), (14, 0, 12), (15, 5, 13),
    (19, 16, 14), (17, 6, 15), (18, 8, 16), (19, 10, 17), (15, 12, 18),
]
N = len(CONNECTIONS)
ADJ = {i: set(c) for i, c in enumerate(CONNECTIONS)}
PURPLE_EDGE = {0, 1}
RED_EDGE = {16, 17}


def connected(s):
    s = set(s)
    start = next(iter(s))
    seen, stack = {start}, [start]
    while stack:
        u = stack.pop()
        for w in ADJ[u] & s:
            if w not in seen:
                seen.add(w)
                stack.append(w)
    return seen == s


def distances_from(src):
    d = {v: 0 for v in src}
    queue = list(src)
    for u in queue:
        for v in ADJ[u]:
            if v not in d:
                d[v] = d[u] + 1
                queue.append(v)
    return d


DIST = distances_from(PURPLE_EDGE)


def mean_dist(g):
    return sum(DIST[v] for v in g) / len(g)


def search(sizes):
    sols = []

    def rec(used, groups):
        k = len(groups)
        if k == len(sizes):
            sols.append(groups)
            return
        rem = set(range(N)) - used
        for c in itertools.combinations(sorted(rem), sizes[k]):
            g = frozenset(c)
            if k == 0 and not PURPLE_EDGE <= g:
                continue
            if not connected(g):
                continue
            if k > 0 and not any(ADJ[v] & groups[-1] for v in g):
                continue
            if k > 0 and mean_dist(g) < mean_dist(groups[-1]):
                continue
            rest = rem - g
            if rest and not connected(rest):
                continue
            if k == len(sizes) - 1 and not RED_EDGE <= g:
                continue
            rec(used | g, groups + [g])

    rec(set(), [])
    return sols


def cone_group_array(groups):
    arr = [None] * N
    for gi, g in enumerate(groups):
        for v in g:
            arr[v] = gi
    return arr


def report(name, groups):
    print(f"{name}:")
    for gi, g in enumerate(groups):
        print(f"  group {gi}: cones {sorted(g)}  mean distance {mean_dist(g):.2f}")
    print("  CONE_GROUP = {" + ", ".join(map(str, cone_group_array(groups))) + "};")
    print()


if __name__ == "__main__":
    sols7 = search((2, 3, 3, 3, 3, 3, 3))
    # prefer strictly increasing mean distance; then take the first found.
    strict7 = [s for s in sols7 if all(mean_dist(s[i]) < mean_dist(s[i + 1]) for i in range(len(s) - 1))]
    best7 = (strict7 or sols7)[0]
    print(f"{len(sols7)} valid 7-group partitions, {len(strict7)} strictly increasing")
    report("7 colors", best7)

    sols6 = search((3, 3, 3, 3, 4, 4))
    reduced7 = [best7[0]] + list(best7[2:])  # 7-table with its second color removed
    best6 = max(sols6, key=lambda s: sum(len(a & b) for a, b in zip(s, reduced7)))
    print(f"{len(sols6)} valid 6-group partitions")
    report("6 colors", best6)
