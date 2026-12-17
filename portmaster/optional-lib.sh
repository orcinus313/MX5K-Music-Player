#!/bin/bash
# Make a static stand-in for a shared library that a firmware may not have.
# Each function jumps to the real one, which is loaded when the program starts;
# without the library the program still starts and <missing> says what a call does.
# usage: optional-lib.sh <triplet> <pkg-config name> <link name> <null|abort> <prefix>
set -euo pipefail
[ $# = 5 ] || { echo "usage: ${0##*/} <triplet> <package> <link-name> <null|abort> <prefix>" >&2; exit 2; }
triplet=$1 package=$2 name=$3 missing=$4 prefix=$5
work=$prefix/optional/$name
mkdir -p "$work" "$prefix/lib/pkgconfig"

shared=$(readlink -f "/usr/lib/$triplet/lib$name.so")
soname=$("$triplet-readelf" -d "$shared" | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p')
version=$(pkg-config --modversion "$package")
"$triplet-nm" -D --defined-only "$shared" | awk '$2 ~ /^[TW]$/ { sub(/@.*/, "", $3); print $3 }' |
    grep -vE '^_(init|fini)$' | sort -u > "$work/functions"
[ -n "$soname" ] && [ -s "$work/functions" ]

{
    echo '.text'
    n=0
    while read -r f; do
        printf '.globl %s\n.type %s,%%function\n%s:\n adrp x16, optional_%s+%d\n ldr x16, [x16, :lo12:optional_%s+%d]\n br x16\n' \
            "$f" "$f" "$f" "$name" $((8 * n)) "$name" $((8 * n))
        n=$((n + 1))
    done < "$work/functions"
    printf '.bss\n.balign 8\n.globl optional_%s\n.hidden optional_%s\noptional_%s: .skip %d\n' "$name" "$name" "$name" $((8 * n))
    echo '.section .note.GNU-stack,"",%progbits'
} > "$work/jump.s"

{
    cat <<EOF
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
extern void *optional_$name[] __attribute__((visibility("hidden")));
static const char *const names[] = {
$(sed 's/.*/"&",/' "$work/functions")
};
static void *missing(void) {
    if ("$missing"[0] == 'a') { fputs("$soname is not usable on this system\n", stderr); abort(); }
    return NULL;
}
__attribute__((constructor)) static void load(void) {
    void *library = dlopen("$soname", RTLD_NOW | RTLD_LOCAL);
    for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) {
        void *f = library ? dlsym(library, names[i]) : NULL;
        optional_$name[i] = f ? f : (void *)missing;
    }
}
EOF
} > "$work/load.c"

"$triplet-gcc-12" -c -o "$work/jump.o" "$work/jump.s"
"$triplet-gcc-12" -O2 -Wall -Werror -c -o "$work/load.o" "$work/load.c"
# One object, so that using any function brings the loader with it.
"$triplet-ld" -r -o "$work/all.o" "$work/jump.o" "$work/load.o"
rm -f "$work/lib$name.a"
"$triplet-ar" rcs "$work/lib$name.a" "$work/all.o"
cat > "$prefix/lib/pkgconfig/$package.pc" <<EOF
Name: $package
Description: loaded at run time when present
Version: $version
Cflags: -I/usr/include -D_REENTRANT
Libs: -L$work -l$name
EOF
echo "$soname: $(wc -l < "$work/functions") functions, optional"
