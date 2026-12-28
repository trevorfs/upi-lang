# Upi benchmarks (experimental)

Heavy-loop programs used to measure the native bytecode VM against the
previous tree-walking executor. Outputs must stay identical; only the
time should change.

- `loop-sum.upi` — `while` loop, 5,000,000 iterations, sum 0..4,999,999.
- `loop-arith.upi` — `while` loop, 2,000,000 iterations of mixed
  arithmetic (`acc + n * 3 - n / 2`).
- `fib-recursive.upi` — naive recursive Fibonacci, `fib 25`
  (about 150,000 function calls).

## Run

```sh
gcc -O2 -o native/upi native/upi.c -lm
time ./native/upi benchmarks/loop-sum.upi          # bytecode VM (default)
time ./native/upi --tree benchmarks/loop-sum.upi   # old tree executor
```

## Results

Measured 2026-12-28 on the development VM, median of 5 runs each,
`gcc -O2`. "Before" is the previous binary (tree-walking executor only);
"after" is the bytecode VM. Absolute times vary by machine; the ratio
is the point.

| Benchmark | Before (tree) | After (bytecode VM) | Speedup |
| --- | ---: | ---: | ---: |
| loop-sum (5M iterations) | 1.481s | 0.705s | 2.10x |
| loop-arith (2M iterations) | 1.181s | 0.470s | 2.51x |
| fib-recursive (fib 25) | 0.080s | 0.037s | 2.16x |

The playground in `../playground/` still uses a JavaScript tree-walking
interpreter, so it does not get this speedup; its results are identical
and covered by its own tests.
