#!/bin/sh
# Install Upi from this source tree. No sudo, no network:
#   ./install.sh                 -> ~/.local (bin/upi, lib/libupi.*, ...)
#   PREFIX=/usr/local ./install.sh
# Upgrading is the same command again with the newer source tree;
# your programs and upi_modules/ are never touched.
set -eu
cd "$(dirname "$0")"
# If this tree came from an archive that dropped exec bits, restore
# them for the scripts `make test` / the wasm build run directly.
chmod +x tests/run_tests.sh playground/build-wasm.sh 2>/dev/null || true
PREFIX="${PREFIX:-$HOME/.local}"
if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists openssl 2>/dev/null; then
  TLS=1
elif [ -f /usr/include/openssl/ssl.h ]; then
  TLS=1
else
  TLS=0
  echo "note: OpenSSL dev files not found, building http-only (https:// will error clearly)"
fi
make TLS=$TLS
make TLS=$TLS install PREFIX="$PREFIX"
echo
echo "Upi $(cat VERSION) installed. Try:"
echo "  $PREFIX/bin/upi --version"
echo "  $PREFIX/bin/upi examples/hello.upi"
case ":$PATH:" in
  *":$PREFIX/bin:"*) ;;
  *) echo "note: $PREFIX/bin is not on your PATH yet" ;;
esac
