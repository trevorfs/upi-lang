#!/bin/sh
# Install a prebuilt Upi release binary (no C compiler needed).
#
#   curl -fsSL https://raw.githubusercontent.com/trevorfs/upi-lang/main/install-release.sh | sh
#
# Downloads the tarball for this OS/architecture from GitHub Releases,
# verifies its published SHA-256, and installs into ~/.local
# (override with UPI_PREFIX). Release binaries are built with TLS:
# http:// and verified https:// both work. OpenSSL is linked
# statically; the host still needs its usual CA certificates
# (or UPI_CA_FILE).
# Pin a version with UPI_VERSION=0.5 (default: latest release).
# Asset naming (must match .github/workflows/release.yml exactly):
#   upi-<version>-<os>-<arch>.tar.gz
# <os> is linux|macos, <arch> is x86_64|arm64 -- uname's amd64/
# aarch64/Darwin spellings are mapped below, never used as-is.
# The tarball's top-level directory is upi-<version>-<os>-<arch>/.
set -eu
REPO="trevorfs/upi-lang"
PREFIX="${UPI_PREFIX:-$HOME/.local}"
case "$(uname -s)" in
    Linux) os=linux ;;
    Darwin) os=macos ;;
    *) echo "error: no prebuilt Upi for $(uname -s); build from source" >&2; exit 1 ;;
esac
case "$(uname -m)" in
    x86_64|amd64) arch=x86_64 ;;
    arm64|aarch64) arch=arm64 ;;
    *) echo "error: no prebuilt Upi for $(uname -m); build from source" >&2; exit 1 ;;
esac
target="$os-$arch"
if [ -n "${UPI_VERSION:-}" ]; then
    # Accept both 0.5 and v0.5; the tarball name has no leading v.
    version="${UPI_VERSION#v}"
    base="https://github.com/$REPO/releases/download/v$version"
else
    base="https://github.com/$REPO/releases/latest/download"
    version=""
fi
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
# With "latest" the exact version is in the redirect; resolve the
# tarball name by asking GitHub for the latest tag first.
if [ -z "$version" ]; then
    tag="$(curl -fsSL -o /dev/null -w '%{url_effective}' \
        "https://github.com/$REPO/releases/latest" | sed 's|.*/tag/||')"
    version="${tag#v}"
    base="https://github.com/$REPO/releases/download/$tag"
fi
if [ -z "$version" ]; then
    echo "error: could not resolve the Upi release version" >&2
    exit 1
fi
tarball="upi-$version-$target.tar.gz"
echo "downloading $tarball"
curl -fsSL -o "$tmp/$tarball" "$base/$tarball"
curl -fsSL -o "$tmp/$tarball.sha256" "$base/$tarball.sha256"
(cd "$tmp" && \
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum -c "$tarball.sha256"
    else
        shasum -a 256 -c "$tarball.sha256"
    fi)
tar -xzf "$tmp/$tarball" -C "$tmp"
src="$tmp/upi-$version-$target"
if [ ! -f "$src/upi" ]; then
    echo "error: $tarball did not contain upi-$version-$target/upi" >&2
    exit 1
fi
mkdir -p "$PREFIX/bin" "$PREFIX/share/upi/stdlib"
install -m 755 "$src/upi" "$PREFIX/bin/upi"
install -m 644 "$src"/stdlib/*.upi "$PREFIX/share/upi/stdlib/"
install -m 644 "$src/README.md" "$src/LICENSE" "$PREFIX/share/upi/"
echo "installed Upi $version to $PREFIX/bin/upi"
case ":$PATH:" in
    *":$PREFIX/bin:"*) ;;
    *) echo "note: add $PREFIX/bin to your PATH" ;;
esac
"$PREFIX/bin/upi" --version
