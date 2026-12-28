# budget-lib

How to split Upi code into a module other programs reuse:
`lib/budget.upi` holds the functions, `main.upi` loads them with
`use "lib/budget.upi"` and calls them like its own.

```sh
cd examples/projects/budget-lib
../../../native/upi main.upi
```

```text
total 222000
biggest 80000
over budget
```

Write your own `lib/` module the same way and share the folder;
that is how a community stdlib starts.
