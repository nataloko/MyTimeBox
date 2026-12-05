#!/bin/bash
# tbxr.sh ARGS...: tools/tbx.py ARGS, retried (up to 6 times) while the command
# arrived garbled (@@ERR unknown / @@ERR args) or got no reply.
for try in 1 2 3 4 5 6; do
    out=$(python3 "$(dirname "$0")/tbx.py" "$@" 2>&1); rc=$?
    if [ $rc -eq 0 ] || ! echo "$out" | grep -qE "@@ERR (unknown|args)|no reply"; then
        echo "$out"; [ $try -gt 1 ] && echo "(tbxr: $try tries)"; exit $rc
    fi
    sleep 0.3
done
echo "$out"; echo "(tbxr: gave up after 6 tries)"; exit 1
