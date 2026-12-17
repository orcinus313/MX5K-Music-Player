#!/bin/sh
set -eu
# Run in the Phase 4C build container, with /build and the read-only /ui-source mounted.
host=/build/per-package/gkd-dap-ui/host
cxx="$host/bin/aarch64-linux-g++"
mkdir -p /build/source-tests
"$cxx" -std=c++17 -pthread -I/ui-source/src /ui-source/tests/catalog-test.cpp \
    /ui-source/src/library.cpp /ui-source/src/storage.cpp -lmpdclient -o /build/source-tests/catalog
"$cxx" -std=c++17 -pthread /ui-source/tests/output-test.cpp -lpulse -o /build/source-tests/output
"$cxx" -std=c++17 -pthread /ui-source/tests/wake-test.cpp /ui-source/src/wake.cpp -o /build/source-tests/wake
