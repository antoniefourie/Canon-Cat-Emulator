#!/bin/sh
# Watchdog recovery test with the real ROMs (part of make romtest).
# Crash the CPU while editing; the watchdog NMI must fire once, the ROM must
# recover the editor, and the document typed before and after must save.
# Run from the repo root. Usage: tests/watchdog-romtest.sh ROMSET...
B=tests/build
TEXT="Watchdog survivor.Still typing."
fail=0
for set in "$@"; do
    rm -f $B/wdt-$set.edsk $B/wdt-$set.nv
    ./catemu --romset $set --log-wdt -n $B/wdt-$set.nv --new-disk $B/wdt-$set.edsk \
        --script scripts/watchdog-recovery.script --headless 4800 >/dev/null 2>$B/wdt-$set.log
    n=$(grep -c "^\[watchdog\] NMI" $B/wdt-$set.log)
    if [ "$n" = 1 ] && grep -a -q -F "$TEXT" $B/wdt-$set.edsk; then
        echo "watchdog test ($set): NMI after the crash, editor recovered, document saved OK"
    else
        echo "watchdog test ($set): FAIL - $n NMI(s); document on disk: $(grep -a -c -F "$TEXT" $B/wdt-$set.edsk)"
        fail=1
    fi
    for f in $B/wdt-[1-4]-*.ppm; do [ -f "$f" ] && mv "$f" "$B/$set-$(basename $f)"; done
done
exit $fail
