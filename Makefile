# Upi build.
#
#   make            build native/upi with HTTPS (OpenSSL TLS)
#   make TLS=0      build http-only, no OpenSSL needed; https:// URLs
#                   then fail with a clear error, never a downgrade
#   make upi        build native/upi and copy it to ./upi
#   make release    TLS build for prebuilt tarballs: link OpenSSL
#                   statically (needs libssl.a/libcrypto.a) so the
#                   binary runs without a matching libssl
#   make test       build (with TLS unless TLS=0) and run all tests
#   make bootstrap  build the self-hosting compiler from the shipped
#                   seed (selfhost/bootstrap.c) with only a C compiler;
#                   no interpreter needed. Then:
#                   ./selfhost/upi-bootstrap program.upi program.c
#   make clean
#   make lib / install / test-embed / dist   (see bottom of this file)
#
# HTTPS needs the OpenSSL development files: libssl-dev on Debian/
# Ubuntu, openssl-devel on Fedora, `brew install openssl` on macOS
# (then build with OPENSSL_PREFIX=$(brew --prefix openssl)).
# If OpenSSL is not available, `make TLS=0` still builds everything
# except https:// support.

CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra
TLS ?= 1
STATIC_TLS ?= 0
UNAME_S := $(shell uname -s)
# dlopen for the optional CUDA driver library (GPU builtins).
ifeq ($(UNAME_S),Linux)
  DL_LDFLAGS := -ldl
else
  DL_LDFLAGS :=
endif

ifeq ($(TLS),1)
  ifdef OPENSSL_PREFIX
    OPENSSL_LIBDIR := $(OPENSSL_PREFIX)/lib
    TLS_CFLAGS := -DUPI_WITH_TLS -I$(OPENSSL_PREFIX)/include
    TLS_SHARED_LDFLAGS := -L$(OPENSSL_PREFIX)/lib -lssl -lcrypto
  else ifneq ($(shell command -v pkg-config 2>/dev/null),)
    OPENSSL_LIBDIR := $(shell pkg-config --variable=libdir openssl 2>/dev/null)
    TLS_CFLAGS := -DUPI_WITH_TLS $(shell pkg-config --cflags openssl 2>/dev/null)
    TLS_SHARED_LDFLAGS := $(shell pkg-config --libs openssl 2>/dev/null || echo -lssl -lcrypto)
  else
    OPENSSL_LIBDIR :=
    TLS_CFLAGS := -DUPI_WITH_TLS
    TLS_SHARED_LDFLAGS := -lssl -lcrypto
  endif
  ifeq ($(STATIC_TLS),1)
    ifeq ($(OPENSSL_LIBDIR),)
      $(error STATIC_TLS=1 needs OPENSSL_PREFIX or pkg-config openssl so libssl.a can be found)
    endif
    ifeq ($(wildcard $(OPENSSL_LIBDIR)/libssl.a),)
      $(error STATIC_TLS=1 needs $(OPENSSL_LIBDIR)/libssl.a and libcrypto.a)
    endif
    TLS_LDFLAGS := $(OPENSSL_LIBDIR)/libssl.a $(OPENSSL_LIBDIR)/libcrypto.a
    # Static libcrypto drags in transitive private dependencies that
    # vary by distro/OpenSSL build (Ubuntu 26.04 / OpenSSL 3.5+:
    # libjitterentropy, zlib, zstd -- without them the link dies with
    # undefined references to jent_* from libcrypto.a). pkg-config
    # knows the list via Libs.private; take it from --static output,
    # minus -lssl/-lcrypto/-L so the explicit .a files above stay the
    # only OpenSSL on the line (a stray -lssl could pull the shared
    # library back in). Skipped with OPENSSL_PREFIX (e.g. Homebrew),
    # whose static OpenSSL has no such private deps.
    ifndef OPENSSL_PREFIX
      TLS_LDFLAGS += $(filter-out -lssl -lcrypto -L%,$(shell pkg-config --static --libs openssl 2>/dev/null))
    endif
    ifeq ($(UNAME_S),Linux)
      TLS_LDFLAGS += -ldl -pthread
    endif
  else
    TLS_LDFLAGS := $(TLS_SHARED_LDFLAGS)
  endif
else
  TLS_CFLAGS :=
  TLS_LDFLAGS :=
endif

all: native/upi

# FORCE: switching TLS=1/TLS=0 must rebuild even if the binary is newer
# than the source, otherwise the old flavor would silently stay.
native/upi_rt_embed.h: native/upi_rt.c native/upi_rt.h native/upi_regex.h tools/embed_rt.py
	python3 tools/embed_rt.py > $@

native/upi: native/upi.c native/upi_regex.h native/upi_emit.inc native/upi_packages.inc native/upi_rt.c native/upi_rt.h native/upi_rt_embed.h FORCE
	$(CC) $(CFLAGS) $(TLS_CFLAGS) -o $@ native/upi.c $(TLS_LDFLAGS) -lm -pthread $(DL_LDFLAGS)

# Release workflow copies ./upi into the tarball. Keep this name.
upi: native/upi
	cp native/upi $@

# Prebuilt GitHub release binaries: TLS on, OpenSSL linked statically.
release: FORCE
	$(MAKE) TLS=1 STATIC_TLS=1 native/upi
	cp native/upi upi

FORCE:

bootstrap: selfhost/upi-bootstrap

selfhost/upi-bootstrap: selfhost/bootstrap.c selfhost/compiler.upi
	$(CC) $(CFLAGS) -o $@ selfhost/bootstrap.c -lm

test: native/upi
	./tests/run_tests.sh
	cd playground && node test.js && node test-wasm.js

# playground/upi.wasm: native interpreter as WebAssembly (WASI SDK,
# see playground/build-wasm.sh). Not committed; Pages builds it.
wasm:
	sh playground/build-wasm.sh

clean:
	rm -f native/upi upi selfhost/upi-bootstrap native/fuzz_upi
	rm -rf build
	rm -f playground/upi.wasm

# Memory-safety fuzzing: deterministic seeded mutator under ASan+UBSan.
# Optional libFuzzer binary: make fuzz-libfuzzer (needs clang).
test-fuzz:
	sh tests/fuzz.sh

fuzz-libfuzzer:
	clang -O1 -g -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer \
	  -DUPI_NO_MAIN -Iinclude -o native/fuzz_upi native/fuzz_upi.c native/upi.c \
	  $(TLS_CFLAGS) $(TLS_LDFLAGS) -lm -pthread

.PHONY: all upi release test clean bootstrap wasm FORCE test-fuzz fuzz-libfuzzer

# ---- install / embed library / distribution ----
#   make lib        build/libupi.a + build/libupi.so (embed API, include/upi.h)
#   make install    install binary, library, header, stdlib, docs, pkg-config
#                   (PREFIX=/usr/local default; DESTDIR for packaging)
#   make uninstall  remove what install put there
#   make test-embed build and run the embedding API test
#   make dist       upi-<version>.tar.gz SOURCE tarball in build/
#                   (release binary tarballs are the different
#                   upi-<version>-<os>-<arch>.tar.gz, built by
#                   .github/workflows/release.yml)
PREFIX ?= /usr/local
DESTDIR ?=
VERSION := $(shell cat VERSION)
BINDIR := $(DESTDIR)$(PREFIX)/bin
LIBDIR := $(DESTDIR)$(PREFIX)/lib
INCLUDEDIR := $(DESTDIR)$(PREFIX)/include
DATADIR := $(DESTDIR)$(PREFIX)/share/upi
PKGCONFIGDIR := $(LIBDIR)/pkgconfig
ifeq ($(TLS),1)
  PKG_LIBS_PRIVATE := -lssl -lcrypto
else
  PKG_LIBS_PRIVATE :=
endif

lib: build/libupi.a build/libupi.so

build/upi-lib.o: native/upi.c native/upi_packages.inc include/upi.h
	mkdir -p build
	$(CC) $(CFLAGS) $(TLS_CFLAGS) -DUPI_NO_MAIN -fPIC -Iinclude -c native/upi.c -o $@

build/libupi.a: build/upi-lib.o
	$(AR) rcs $@ build/upi-lib.o

build/libupi.so: build/upi-lib.o
	$(CC) -shared -o $@ build/upi-lib.o $(TLS_LDFLAGS) -lm -pthread $(DL_LDFLAGS)

build/upi.pc: Makefile VERSION
	mkdir -p build
	printf '%s\n' \
	  'prefix=$(PREFIX)' \
	  'exec_prefix=$${prefix}' \
	  'libdir=$${exec_prefix}/lib' \
	  'includedir=$${prefix}/include' \
	  '' \
	  'Name: upi' \
	  'Description: Upi sentence-like language interpreter (embed API)' \
	  'Version: $(VERSION)' \
	  'Libs: -L$${libdir} -lupi' \
	  'Libs.private: $(PKG_LIBS_PRIVATE) -lm' \
	  'Cflags: -I$${includedir}' > $@

install: native/upi lib build/upi.pc
	install -d $(BINDIR) $(LIBDIR) $(INCLUDEDIR) $(DATADIR)/stdlib \
	  $(DATADIR)/docs $(DATADIR)/examples $(PKGCONFIGDIR)
	install -m 755 native/upi $(BINDIR)/upi
	install -m 644 build/libupi.a $(LIBDIR)/libupi.a
	install -m 755 build/libupi.so $(LIBDIR)/libupi.so
	install -m 644 include/upi.h $(INCLUDEDIR)/upi.h
	install -m 644 build/upi.pc $(PKGCONFIGDIR)/upi.pc
	install -m 644 stdlib/*.upi $(DATADIR)/stdlib/
	install -m 644 README.md CHANGELOG.md LICENSE VERSION $(DATADIR)/
	install -m 644 docs/*.md $(DATADIR)/docs/
	install -m 644 examples/*.upi $(DATADIR)/examples/
	@echo "installed Upi $(VERSION) to $(PREFIX) (stdlib: $(PREFIX)/share/upi/stdlib)"
	@echo "stdlib is found automatically on Linux; elsewhere set UPI_HOME=$(PREFIX)/share/upi"

uninstall:
	rm -f $(BINDIR)/upi $(LIBDIR)/libupi.a $(LIBDIR)/libupi.so \
	  $(INCLUDEDIR)/upi.h $(PKGCONFIGDIR)/upi.pc
	rm -rf $(DATADIR)

test-embed: lib
	$(CC) $(CFLAGS) -Iinclude tests/embed_test.c -o build/embed_test \
	  -Lbuild -lupi $(TLS_LDFLAGS) -lm -pthread -Wl,-rpath,$(CURDIR)/build
	./build/embed_test

dist:
	rm -rf build/upi-$(VERSION) build/upi-$(VERSION).tar.gz
	mkdir -p build/upi-$(VERSION)
	cp -R README.md CHANGELOG.md CONTRIBUTING.md LICENSE VERSION ROADMAP.md Makefile \
	  CMakeLists.txt package.json index.d.ts install.sh install-release.sh \
	  native include docs examples stdlib packages playground selfhost \
	  tests benchmarks assets packaging build/upi-$(VERSION)/
	rm -f build/upi-$(VERSION)/native/upi \
	  build/upi-$(VERSION)/selfhost/upi-bootstrap \
	  build/upi-$(VERSION)/playground/upi.wasm
	find build/upi-$(VERSION) -name __pycache__ -type d -prune -exec rm -rf {} +
	# Scripts must arrive executable in the tarball (./install.sh and
	# `make test` -> ./tests/run_tests.sh depend on it). cp -R only
	# inherits whatever mode the working tree happened to have, and
	# modes are easily lost by tools that push files without them,
	# so set the bits explicitly in staging before tarring.
	chmod 755 build/upi-$(VERSION)/install.sh \
	  build/upi-$(VERSION)/install-release.sh \
	  build/upi-$(VERSION)/tests/run_tests.sh \
	  build/upi-$(VERSION)/playground/build-wasm.sh
	tar -czf build/upi-$(VERSION).tar.gz -C build upi-$(VERSION)
	rm -rf build/upi-$(VERSION)
	@echo "build/upi-$(VERSION).tar.gz"

.PHONY: lib install uninstall test-embed dist
