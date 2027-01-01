# GPU compute

Upi can run AI/data arithmetic on an NVIDIA GPU through CUDA, with
an automatic CPU fallback. The same program runs on a machine with
no GPU and produces the same results, only slower on large inputs.

```
use "gpu"

show gpu available
show gpu info

let a be list of 1 and 2 and 3
let b be list of 4 and 5 and 6
show gpu add a and b        # [5, 7, 9]
show gpu multiply a and b   # [4, 10, 18]
show gpu dot a and b        # 32
show gpu sum a              # 6
show gpu relu a             # negatives become 0

let m be list of (list of 1 and 2) and (list of 3 and 4)
let n be list of (list of 5 and 6) and (list of 7 and 8)
show gpu matmul m and n     # [[19, 22], [43, 50]]
```

## Phrases

| Phrase | Result |
| --- | --- |
| `gpu available` | `1` when a CUDA device is usable, else `0` |
| `gpu info` | record with `available`, `backend` (`"cuda"` or `"cpu"`), `name`, `memory_mb`, `major`, `minor` |
| `gpu add a and b` | element-wise sum of two flat number lists |
| `gpu multiply a and b` | element-wise product |
| `gpu dot a and b` | dot product, one number |
| `gpu sum a` | sum of a flat number list |
| `gpu relu a` | element-wise `max(0, x)` |
| `gpu matmul a and b` | matrix product of two lists of row lists |

Call-style aliases work too: `gpu_available()`, `gpu_info()`,
`gpu_add(a, b)`, `gpu_mul(a, b)`, `gpu_dot(a, b)`, `gpu_sum(a)`,
`gpu_relu(a)`, and `gpu_matmul(a, b)`.

The `gpu` standard library module (`use "gpu"`) adds `gpu_backend`
(`"cuda"` or `"cpu"`), `gpu_name`, and `gpu_scale numbers and
factor`.

## How it works

- Arithmetic is float32, the working precision of AI/data code.
  Inputs are Upi numbers (doubles) converted to float32; results
  come back as Upi numbers. Very large integers lose precision,
  exactly as they do in other float32 tensor libraries.
- CUDA is loaded at runtime from the driver library (`libcuda`).
  Building Upi needs no CUDA toolkit, and the binary runs on
  machines with no GPU. Kernels ship as embedded PTX
  (`.version 7.0`, `.target sm_50`) and are JIT-compiled by the
  driver for the device present, so one binary covers Maxwell
  and newer GPUs as long as the installed driver accepts PTX 7.0
  (CUDA 11.0-era drivers and later). Older drivers or pre-Maxwell
  devices fail initialization and fall back to the CPU. Set
  `UPI_GPU_PROFILE=1` to print upload/kernel/download timings for
  each GPU operation to stderr.
- Small inputs stay on the CPU, where they are faster than a GPU
  round trip. Thresholds are set from T4 measurements (see
  benchmarks/gpu/gpu_report.md): matmul uses the GPU from
  128x128, element-wise and reduction ops from 4,194,304
  elements, because list conversion and transfer dominate them
  at smaller sizes. Set `UPI_GPU=1` to force the GPU path
  whenever a device is present, or `UPI_GPU=0` to force the CPU
  path. The first GPU operation in a process also pays CUDA
  context creation and PTX JIT compilation.
- `gpu dot` and `gpu sum` reduce with atomic adds on the GPU, so
  the last bits of a large reduction can vary between runs, as in
  other GPU tensor libraries. The CPU path sums in list order.
- Errors are clear and early: mismatched lengths, non-number list
  items, ragged matrices, and mismatched matmul inner dimensions
  are runtime errors with a message naming the problem. A CUDA
  failure after a device was selected is an error, never a silent
  fallback to different results.

## Limits of this first version

- Each operation uploads its inputs and downloads its result.
  There is no persistent tensor type yet, so chaining many small
  operations pays the transfer cost each time. Batch work into
  larger lists, and prefer `gpu matmul` over hand-written loops.
- The playground implements the same phrases on the CPU in
  float32 (no WebGPU yet), and the WASM build compiles without
  CUDA and uses the CPU path. The self-hosted compiler does not
  implement the gpu phrases yet.
- One device (device 0), no streams, no custom kernels, no
  autograd. Those are the natural next steps once the tensor
  type exists.
