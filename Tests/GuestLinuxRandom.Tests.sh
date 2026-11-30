#!/bin/sh
set -eu
repository=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
temporary=$(mktemp -d)
trap 'rm -rf -- "$temporary"' EXIT HUP INT TERM
${CXX:-g++} -std=c++17 -Wall -Wextra -Wpedantic -Werror \
    "$repository/Tests/GuestLinuxRandomTests.cpp" -Wl,--wrap=fstat -o "$temporary/guest-linux-random-tests"
"$temporary/guest-linux-random-tests"
