#!/bin/bash
# Fuzz-test ./code against the Python reference.
# usage: run_tests.sh [binary]
set -u
BIN=${1:-./code}
REF="python3 tests/ref.py"
FAIL=0

run_case() {
    # $1 = name, $2 = input file, $3 = number of chunks to split into (continuation)
    local name="$1" infile="$2" chunks="$3"
    local dir
    dir=$(mktemp -d)
    cp "$BIN" "$dir/code"
    if [ "$chunks" -le 1 ]; then
        (cd "$dir" && ./code < "$infile" > got.txt 2> err.txt)
    else
        # split input: first line n, then split command lines into chunks
        python3 - "$infile" "$chunks" "$dir" <<'EOF'
import sys
infile, chunks, outdir = sys.argv[1], int(sys.argv[2]), sys.argv[3]
with open(infile) as f:
    lines = f.read().split('\n')
n = int(lines[0])
cmds = [l for l in lines[1:] if l.strip()]
per = (n + chunks - 1) // chunks
for c in range(chunks):
    part = cmds[c*per:(c+1)*per]
    with open(f"{outdir}/part{c}.in", 'w') as g:
        g.write(str(len(part)) + '\n')
        g.write('\n'.join(part) + ('\n' if part else ''))
EOF
        : > "$dir/got.txt"
        for c in $(seq 0 $((chunks-1))); do
            (cd "$dir" && ./code < "part$c.in" >> got.txt 2>> err.txt) || { echo "[$name] chunk $c RUNTIME ERROR"; FAIL=1; cat "$dir/err.txt"; return; }
        done
    fi
    python3 tests/ref.py < "$infile" > "$dir/exp.txt"
    if cmp -s "$dir/got.txt" "$dir/exp.txt"; then
        echo "[$name] OK ($(wc -c < "$dir/got.txt") bytes output)"
    else
        echo "[$name] MISMATCH"
        diff "$dir/exp.txt" "$dir/got.txt" | head -20
        echo "  (dir kept: $dir)"
        FAIL=1
        return
    fi
    rm -rf "$dir"
}

echo "== sample test =="
cat > /tmp/sample.in <<'EOF'
8
insert FlowersForAlgernon 1966
insert CppPrimer 2012
insert Dune 2021
insert CppPrimer 2001
find CppPrimer
find Java
delete Dune 2021
find Dune
EOF
run_case sample /tmp/sample.in 1

echo "== edge cases =="
cat > /tmp/edge.in <<'EOF'
12
find empty
insert a 0
find a
insert a 2147483647
find a
delete a 0
find a
delete a 999
insert a 0
find a
delete zz 1
find zz
EOF
run_case edge /tmp/edge.in 1

echo "== random fuzz, single run =="
for seed in 1 2 3 4 5 6 7 8; do
    for style in few many mixed long; do
        python3 tests/gen.py $seed 3000 $style > /tmp/fuzz_${seed}_${style}.in
        run_case "fuzz-s$seed-$style" /tmp/fuzz_${seed}_${style}.in 1
        [ $FAIL -ne 0 ] && exit 1
    done
done

echo "== continuation (2 runs share db file) =="
for seed in 11 12 13; do
    for style in mixed many; do
        python3 tests/gen.py $seed 4000 $style > /tmp/cont_${seed}_${style}.in
        run_case "cont-s$seed-$style" /tmp/cont_${seed}_${style}.in 2
        [ $FAIL -ne 0 ] && exit 1
    done
done

echo "== continuation (3 runs) =="
python3 tests/gen.py 21 6000 mixed > /tmp/cont3.in
run_case cont3 /tmp/cont3.in 3

echo
if [ $FAIL -eq 0 ]; then echo "ALL TESTS PASSED"; else echo "FAILURES PRESENT"; exit 1; fi
