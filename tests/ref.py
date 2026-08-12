#!/usr/bin/env python3
"""Reference implementation for Problem 015 (file storage KV)."""
import sys

def main():
    data = {}
    inp = sys.stdin.buffer.read().split()
    pos = 0
    n = int(inp[pos]); pos += 1
    out = []
    for _ in range(n):
        cmd = inp[pos]; pos += 1
        if cmd == b'insert':
            idx = inp[pos]; val = int(inp[pos+1]); pos += 2
            data.setdefault(idx, set()).add(val)
        elif cmd == b'delete':
            idx = inp[pos]; val = int(inp[pos+1]); pos += 2
            s = data.get(idx)
            if s is not None:
                s.discard(val)
        else:  # find
            idx = inp[pos]; pos += 1
            s = data.get(idx)
            if not s:
                out.append('null')
            else:
                out.append(' '.join(str(v) for v in sorted(s)))
    sys.stdout.write('\n'.join(out) + ('\n' if out else ''))

if __name__ == '__main__':
    main()
