# Upi GPU v1 benchmark report

Measured 2027-01-02 on a Google Colab Tesla T4 (15,360 MiB,
compute capability 7.5) with the native interpreter built by
`make TLS=0`. Programs build their inputs once, then repeat the
operation; per-op times subtract a build-only baseline run. The
first GPU operation in a process pays CUDA context creation and
PTX JIT compilation, about 0.35–0.6 s on a fresh Colab VM; that
cost is in the baseline, not in the per-op numbers, except where
baseline variance makes small per-op estimates noisy.

## Correctness on the T4

With `UPI_GPU=1`, `gpu available` returned `1` and `gpu info`
reported `{"available": 1, "backend": "cuda", "name": "Tesla T4",
"memory_mb": 14912, "major": 7, "minor": 5}`. Add, multiply, dot,
sum, relu, and non-square matmul matched the CPU backend exactly
on the test values, including a 100,000-element add/dot/sum
(300000 / 200000 / 100000) and a 128x128 matmul of ones (128).

During 200 repetitions of a 512x512 matmul, `nvidia-smi` showed
peak GPU utilization 19% and peak memory 109 MiB; memory returned
to 0 MiB after the process exited. 10,000 repeated small
`gpu_add` calls completed without error or leftover allocation.

## Matmul: GPU wins clearly

Per-operation time, CPU vs GPU:

| Size | CPU | GPU |
| --- | ---: | ---: |
| 128x128 | 2.5 ms | under 1 ms (baseline noise) |
| 256x256 | 21.5 ms | 0.7 ms |
| 512x512 | 222.7 ms | under 5 ms (baseline noise) |
| 1024x1024 | 3428.7 ms | 0.5 ms |

The naive one-thread-per-output kernel is already 30x or more
faster than the CPU backend from 256x256 up, because the
arithmetic grows with the cube of the size while transfer grows
with the square.

## Element-wise add: CPU wins at measured sizes

Per-operation time, CPU vs GPU:

| Elements | CPU | GPU |
| ---: | ---: | ---: |
| 4,000 | 0.04 ms | baseline noise |
| 16,000 | 0.21 ms | 0.31 ms |
| 64,000 | 1.03 ms | 1.12 ms |
| 256,000 | 4.20 ms | 5.17 ms |
| 1,000,000 | 9.45 ms | 15.16 ms |

Both paths pay list-to-float32 and float32-to-list conversion;
the GPU path additionally pays device allocation, upload,
download, and synchronization per call, and the kernel itself is
memory-bound. At these sizes that overhead is never recovered.

## Thresholds chosen from these numbers

- `gpu matmul` uses the GPU automatically from 128x128
  (2,097,152 multiply-adds of work).
- Element-wise and reduction ops use the GPU automatically only
  from 4,194,304 elements; below that the CPU path is faster on
  the measured hardware. `UPI_GPU=1` forces the GPU path at any
  size, which is how the correctness and stress runs above were
  produced.
- Persistent tensors (GPU v2) are the fix for element-wise work:
  keeping data in VRAM removes the per-call conversion and
  transfer that dominate v1.

## Upload / kernel / download split

With `UPI_GPU_PROFILE=1`, after a warmup operation, on the T4:

| Operation | Upload | Kernel | Download | Total |
| --- | ---: | ---: | ---: | ---: |
| add, 1,000,000 elements | 2.075 ms | 0.124 ms | 3.166 ms | 5.365 ms |
| dot, 1,000,000 elements | 2.066 ms | 3.529 ms | 0.516 ms | 6.111 ms |
| matmul, 512x512 | 0.685 ms | 0.793 ms | 0.498 ms | 1.976 ms |

The add kernel itself is nearly free; transfer dominates, which
is why the CPU backend wins element-wise work in v1. The dot
kernel is slow for its size because every thread atomic-adds to
one float; a tree reduction is the obvious v1.1 fix.
