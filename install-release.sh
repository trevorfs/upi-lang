#!/bin/sh
# Install a prebuilt Upi release binary (no C compiler, no OpenSSL).
#
#   curl -fsSL https://raw.githubusercontent.com/trevorfs/upi-lang/main/install-release.sh | sh
#
# Downloads the tarball for this OS/architecture from GitHub Releases,
# verifies its published SHA-256, and installs into ~/.local
# (override with UPI_PREFIX). Release binaries are built without TLS:
# http:// works, https:// fails with a clear error and is never
# downgraded. For https, build from source instead (./install.sh).
# Pin a version with UPI_VERSION=0.5 (default: latest release).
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
    version="$UPI_VERSION"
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
