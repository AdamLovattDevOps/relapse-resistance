#!/bin/bash
# Launch the Relapse: Resistance port. Runs from anywhere; assets are resolved
# relative to this script.
cd "$(dirname "$(readlink -f "$0")")" || exit 1

LEVEL="${1:-level1}"
shift 2>/dev/null

if [ ! -x ./relapse ]; then
    echo "relapse binary not built. Build it with:"
    echo "  make            # or: docker run --rm -v "$(pwd)/..":/work relapse-build make -C port"
    exit 1
fi

exec ./relapse --level "$LEVEL" --fullscreen "$@"
