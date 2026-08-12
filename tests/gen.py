#!/usr/bin/env python3
"""Random operation generator for Problem 015."""
import sys, random, string

def rand_idx(rng, style, i):
    if style == 'few':
        return 'idx%d' % rng.randrange(5)
    if style == 'many':
        return 'k%d' % rng.randrange(5000)
    if style == 'sorted':
        return 'key%07d' % i
    if style == 'reversed':
        return 'key%07d' % (10000000 - i)
    if style == 'long':
        return ''.join(rng.choice(string.ascii_letters + string.digits + '!@#$%^&*-_=+.,;:') for _ in range(64))
    # mixed
    r = rng.random()
    if r < 0.3:
        return 'a%d' % rng.randrange(50)
    if r < 0.6:
        return 'b%d' % rng.randrange(2000)
    return ''.join(rng.choice(string.ascii_lowercase) for _ in range(rng.randint(1, 64)))

def main():
    seed = int(sys.argv[1]) if len(sys.argv) > 1 else 1
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 10000
    style = sys.argv[3] if len(sys.argv) > 3 else 'mixed'
    rng = random.Random(seed)
    ops = []
    stored = {}  # idx -> set(vals), to generate valid deletes/avoid duplicate inserts
    total_entries = 0
    indices = []
    for i in range(n):
        r = rng.random()
        # keep total stored entries <= 100000
        can_insert = total_entries < 100000
        if can_insert and (r < 0.45 or not indices):
            idx = rand_idx(rng, style, i)
            # pick a value not already stored under idx
            s = stored.setdefault(idx, set())
            if len(s) > 2000:
                # too crowded, force find/delete
                if s and rng.random() < 0.5:
                    v = rng.choice(tuple(s))
                    ops.append(('delete', idx, v)); s.discard(v); total_entries -= 1
                else:
                    ops.append(('find', idx, None))
                continue
            while True:
                v = rng.randrange(0, 2**31)
                if v not in s:
                    break
            s.add(v); total_entries += 1
            if idx not in indices or rng.random() < 0.3:
                indices.append(idx)
            ops.append(('insert', idx, v))
        elif r < 0.75 and indices:
            # delete: sometimes existing, sometimes not
            idx = rng.choice(indices)
            s = stored.get(idx, set())
            if s and rng.random() < 0.8:
                v = rng.choice(tuple(s))
            else:
                v = rng.randrange(0, 2**31)
            ops.append(('delete', idx, v))
            if v in s:
                s.discard(v); total_entries -= 1
        elif indices:
            idx = rng.choice(indices)
            ops.append(('find', idx, None))
        else:
            ops.append(('find', 'nothing', None))
    lines = [str(n)]
    for op in ops:
        if op[2] is None:
            lines.append('%s %s' % (op[0], op[1]))
        else:
            lines.append('%s %s %d' % op)
    sys.stdout.write('\n'.join(lines) + '\n')

if __name__ == '__main__':
    main()
