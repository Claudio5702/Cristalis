#!/bin/sh
# The game's second program on Linux (3.11, as direct.c on Windows): "<stem>-direct" beside "<stem>"
# starts it with --direct, straight into the game, for Steam ("Add a non-Steam game") and the games
# libraries. tools/linux_package.sh puts it in the archive; its own arguments follow --direct.
here=$(cd "$(dirname "$0")" && pwd)
me=$(basename "$0")
exec "$here/${me%-direct}" --direct "$@"
