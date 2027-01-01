#!/bin/sh
# For a file manager that runs scripts: `scfa test shipped`, documented in cmake/launch/commands/test/shipped.cmake.
file=$(readlink -f "$0") || exit
exec sh "${file%/*}/../double-click.sh" test shipped "$@"
