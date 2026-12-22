#!/bin/sh
# Editor save-and-load test with the real ROMs (part of make romtest).
#   1. fresh Cat + blank disk: type, DISK      -> the text is in the image
#   2. fresh Cat + that disk: auto-load, type, DISK -> both sentences, in a row
# Run from the repo root. Usage: tests/editor-save-load.sh ROMSET...
# Extra catemu options can be given in CATEMU_ARGS (e.g. "--ram 256").
B=tests/build
FIRST="Saved by catemu."
BOTH="Saved by catemu. Loaded and saved again."
fail=0
for set in "$@"; do
    rm -f $B/editor-$set.edsk $B/editor-$set-2.edsk $B/editor-$set-1.nv $B/editor-$set-2.nv
    ./catemu $CATEMU_ARGS --log-wdt --romset $set -n $B/editor-$set-1.nv --new-disk $B/editor-$set.edsk --log-fdc \
        --script scripts/editor-save.script --headless 4800 >/dev/null 2>$B/editor-$set-1.log
    if grep -a -q -F "$FIRST" $B/editor-$set.edsk; then
        echo "editor test ($set): save to a blank disk OK"
    else
        echo "editor test ($set): FAIL - typed text not found on the disk"; fail=1; continue
    fi
    cp $B/editor-$set.edsk $B/editor-$set-2.edsk
    ./catemu $CATEMU_ARGS --log-wdt --romset $set -n $B/editor-$set-2.nv -d $B/editor-$set-2.edsk --log-fdc \
        --script scripts/editor-load.script --headless 4800 >/dev/null 2>$B/editor-$set-2.log
    if grep -a -q -F "$BOTH" $B/editor-$set-2.edsk; then
        echo "editor test ($set): load at power-on and save over the document OK"
    else
        echo "editor test ($set): FAIL - reloaded document not found on the disk"; fail=1
    fi
    for p in 1 2 3 4; do [ -f $B/editor-$p-*.ppm ] && for f in $B/editor-$p-*.ppm; do mv "$f" "$B/$set-$(basename $f)"; done; done
done
exit $fail
