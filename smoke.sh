#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")"
export DUET_TEST=$(mktemp -d)
echo "$DUET_TEST"
unset DUET_LIVE
export XDG_DATA_HOME=$DUET_TEST XDG_CONFIG_HOME=$DUET_TEST XDG_CACHE_HOME=$DUET_TEST
build/duet >"$DUET_TEST/log" 2>&1 &
pid=$!
for _ in {1..70}; do
    if ! kill -0 "$pid" 2>/dev/null; then break; fi
    if grep -Eq 'Right Call received (59[0-9]|60[0-9])' "$DUET_TEST/log" &&
       grep -Eq 'Left Call received (119[0-9]|120[0-9])' "$DUET_TEST/log"; then break; fi
    sleep 1
done
pactl list short sources
pactl list short sinks
pactl list short source-outputs
pactl list short sink-inputs
wait "$pid" || { cat "$DUET_TEST/log"; exit 1; }
tail -25 "$DUET_TEST/log"
grep -Eq 'Right Call received (59[0-9]|60[0-9])' "$DUET_TEST/log"
grep -Eq 'Left Call received (119[0-9]|120[0-9])' "$DUET_TEST/log"
sleep 1
if pactl list short sources | grep -q 'duet\.'; then exit 1; fi
echo 'Duet OK'
