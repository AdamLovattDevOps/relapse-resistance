#!/bin/bash
# Gate every platform we ship with the same suite. A port is not done until
# this passes on it.
cd "$(dirname "$(readlink -f "$0")")/.." || exit 1
fail=0
for target in linux appimage windows android; do
    echo "############ $target ############"
    ./venv/bin/python tools/e2e_test.py all --target "$target" || fail=1
done
echo
[ $fail -eq 0 ] && echo "ALL PLATFORMS PASS" || echo "SOME PLATFORMS FAILED"
exit $fail
