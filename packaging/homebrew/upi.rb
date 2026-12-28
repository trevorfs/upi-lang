# Homebrew formula template for Upi.
#
# This is not published yet: Homebrew installs from a tap, so the
# owner first creates a tap repo (e.g. trevorfs/homebrew-upi), copies
# this file to Formula/upi.rb there, and fills in the version and the
# SHA-256 of the release tarball (published next to each tarball by
# .github/workflows/release.yml). Asset names are canonical:
# upi-<version>-<os>-<arch>.tar.gz, <os> in {linux, macos},
# <arch> in {x86_64, arm64}; the tarball's top-level directory is
# upi-<version>-<os>-<arch>/ and Homebrew strips it, so install
# below sees upi, stdlib/, README.md, LICENSE at the top. Then:
#   brew tap trevorfs/upi && brew install upi
# Release binaries are built without TLS (see release.yml): http://
# works, https:// is a clear error, never a silent downgrade.
class Upi < Formula
  desc "Sentence-like programming language (experimental)"
  homepage "https://github.com/trevorfs/upi-lang"
  version "__VERSION__"
  license "MIT"

  on_macos do
    on_arm do
      url "https://github.com/trevorfs/upi-lang/releases/download/v#{version}/upi-#{version}-macos-arm64.tar.gz"
      sha256 "__SHA256_MACOS_ARM64__"
    end
    on_intel do
      url "https://github.com/trevorfs/upi-lang/releases/download/v#{version}/upi-#{version}-macos-x86_64.tar.gz"
      sha256 "__SHA256_MACOS_X86_64__"
    end
  end

  on_linux do
    on_arm do
      url "https://github.com/trevorfs/upi-lang/releases/download/v#{version}/upi-#{version}-linux-arm64.tar.gz"
      sha256 "__SHA256_LINUX_ARM64__"
    end
    on_intel do
      url "https://github.com/trevorfs/upi-lang/releases/download/v#{version}/upi-#{version}-linux-x86_64.tar.gz"
      sha256 "__SHA256_LINUX_X86_64__"
    end
  end

  def install
    bin.install "upi"
    (share/"upi/stdlib").install Dir["stdlib/*.upi"]
    (share/"upi").install "README.md", "LICENSE"
  end

  test do
    assert_match "Upi", shell_output("#{bin}/upi --version")
    (testpath/"hello.upi").write('show "Hello" then 2 + 3')
    assert_match "Hello 5", shell_output("#{bin}/upi hello.upi")
  end
end
