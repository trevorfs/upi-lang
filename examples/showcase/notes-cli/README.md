# Notes CLI

A small command-line notes app. It uses the `cli` and `mathx`
standard library modules, optional types, and files.

```sh
# from the repo root, after make
./native/upi examples/showcase/notes-cli/main.upi --file notes.txt add "buy milk"
./native/upi examples/showcase/notes-cli/main.upi --file notes.txt list
./native/upi build examples/showcase/notes-cli/main.upi -o notes
./notes --file notes.txt list
```
