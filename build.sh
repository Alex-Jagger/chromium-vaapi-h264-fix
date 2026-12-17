#!/usr/bin/env bash
set -euo pipefail
umask 077
source_dir=$1
build_dir=$2
[[ -e "$build_dir" ]] && { printf 'Refusing to overwrite existing build: %s\n' "$build_dir" >&2; exit 1; }
# Build under the same filesystem, test, then publish by rename. Never rewrite a
# shared object that may be mapped by an existing browser process.
stage_dir=$(mktemp -d "${build_dir}.build.XXXXXX")
trap 'printf "Incomplete build retained at %s\n" "$stage_dir" >&2' ERR
/usr/bin/gcc -std=c11 -Wall -Wextra -Werror -O2 -fPIC -fvisibility=hidden \
    -shared "$source_dir/wrapper.c" -ldl -pthread -o "$stage_dir/radeonsi_drv_video.so"
/usr/bin/gcc -std=c11 -Wall -Wextra -Werror -g \
    "$source_dir/test.c" -ldl -pthread -o "$stage_dir/test"
"$stage_dir/test"
if [[ -x /usr/bin/valgrind ]]; then
    /usr/bin/valgrind --leak-check=full --errors-for-leak-kinds=all \
        --error-exitcode=88 --log-file="$stage_dir/valgrind.log" "$stage_dir/test"
fi
/usr/bin/mv -T "$stage_dir" "$build_dir"
