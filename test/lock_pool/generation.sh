#!/bin/sh
## kc3
## Copyright from 2022 to 2027 kmx.io <contact@kmx.io>
##
## Permission is hereby granted to use this software granted the above
## copyright notice and this permission paragraph are included in all
## copies and substantial portions of this software.
##
## THIS SOFTWARE IS PROVIDED "AS-IS" WITHOUT ANY GUARANTEE OF
## PURPOSE AND PERFORMANCE. IN NO EVENT WHATSOEVER SHALL THE
## AUTHOR BE CONSIDERED LIABLE FOR THE USE AND PERFORMANCE OF
## THIS SOFTWARE.

set -eu

src=$1
make=$2
outputs='pool__mutex.c pool__mutex.h pool__rwlock.c pool__rwlock.h
pool__uw.c pool__uw.h'
mkdir -p .build
fixture=$(mktemp -d .build/generation.XXXXXXXX)
trap 'rm -rf "$fixture"' EXIT
trap 'exit 1' HUP INT TERM
cp "$src/libkc3/pool.c.in" "$src/libkc3/pool.h.in" "$fixture/"
cat "$src/libkc3/gen.mk" "$src/test/lock_pool/gen.mk" > "$fixture/gen.mk"
: > "$fixture/sources.mk"
mkdir "$fixture/expected"

generate () {
    (cd "$fixture" && "$make" -s -f gen.mk gen \
        "GENERATED_FILES=$outputs")
}

baseline () {
    touch -t 200001010000 "$fixture/pool.c.in" "$fixture/pool.h.in" \
        "$fixture/gen.mk" "$fixture/sources.mk"
    touch -t 200101010000 "$fixture/reference"
    for output in $outputs; do
        touch -r "$fixture/reference" "$fixture/$output"
    done
}

generate
for output in $outputs; do
    if grep -E '_(TYPE|NAME)\$' "$fixture/$output"; then
        exit 1
    fi
    cp "$fixture/$output" "$fixture/expected/$output"
    case "$output" in
        pool__mutex.*|pool__rwlock.*)
            cmp "$fixture/$output" "$src/libkc3/$output"
            ;;
    esac
done

baseline
generate
for output in $outputs; do
    cmp "$fixture/$output" "$fixture/expected/$output"
    test ! "$fixture/$output" -nt "$fixture/reference"
done

for extension in c h; do
    baseline
    printf '\n' >> "$fixture/pool.$extension.in"
    touch -t 200201010000 "$fixture/pool.$extension.in"
    generate
    for output in $outputs; do
        case "$output" in
            *.$extension)
                test "$fixture/$output" -nt "$fixture/reference"
                if cmp -s "$fixture/$output" "$fixture/expected/$output"; then
                    exit 1
                fi
                ;;
            *)
                test ! "$fixture/$output" -nt "$fixture/reference"
                cmp "$fixture/$output" "$fixture/expected/$output"
                ;;
        esac
    done
    cp "$src/libkc3/pool.$extension.in" "$fixture/pool.$extension.in"
    for output in $outputs; do
        cp "$fixture/expected/$output" "$fixture/$output"
    done
done

baseline
sed 's/s_mutex\/g/s_mutex \/g/' "$fixture/gen.mk" > "$fixture/changed.mk"
mv "$fixture/changed.mk" "$fixture/gen.mk"
touch -t 200201010000 "$fixture/gen.mk"
generate
for output in $outputs; do
    test "$fixture/$output" -nt "$fixture/reference"
    case "$output" in
        pool__mutex.*)
            if cmp -s "$fixture/$output" "$fixture/expected/$output"; then
                exit 1
            fi
            ;;
        *) cmp "$fixture/$output" "$fixture/expected/$output" ;;
    esac
done

cat "$src/libkc3/gen.mk" "$src/test/lock_pool/gen.mk" > "$fixture/gen.mk"
touch -t 199901010000 "$fixture"/pool__*.[ch]
generate
for output in $outputs; do
    cmp "$fixture/$output" "$fixture/expected/$output"
    if ! cmp -s "$fixture/$output" ".build/$output"; then
        cp "$fixture/$output" ".build/$output"
    fi
done
echo 'lock_pool generation: OK'
