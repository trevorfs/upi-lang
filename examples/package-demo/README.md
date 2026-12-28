# Package demo

From this folder:

```sh
../../native/upi install ../../packages/greet
../../native/upi packages
../../native/upi main.upi
```

Expected output:

```text
installed greet 0.1.0 into upi_modules/greet (2 files)
use it with: use "greet"
greet 0.1.0
Hello lopan
HELLO LOPAN
```

Installing copies the package into `upi_modules/` here and records it
in `upi.json`. Remove it again with `../../native/upi remove greet`.
