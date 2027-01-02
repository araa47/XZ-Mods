#!/bin/sh
# The zig of the ziglang Python package. Zig 0.16 warns about guarded table macros that divide by zero in a branch that is
# never taken; with -Werror that would stop the build.
zig=$(python3 -c 'import ziglang, os; print(os.path.dirname(ziglang.__file__))')/zig
if [ "$1" = cc ]; then
    shift
    # The screen previews leave out functions they never call; the Mac linker wants to be told.
    [ "$(uname)" = Darwin ] && set -- "$@" -Wl,-undefined,dynamic_lookup
    exec "$zig" cc "$@" -Wno-error=division-by-zero
fi
exec "$zig" "$@"
