#!/bin/sh
# Serial port test with the real ROMs (part of make romtest).
#   v2.40: set the port up in SETUP, send text over RS-232 -> it lands in the
#          document; DISK saves it -> the text is on the disk
#   v1.74: catterm (disks/catterm.edsk) sends what's typed on the Cat over
#          RS-232 -> the typed text comes out of catemu
# Run from the repo root.
B=tests/build
fail=0

rm -f $B/serial-240.nv $B/serial-240.edsk
./catemu -n $B/serial-240.nv --script scripts/serial-setup.script --headless 2000 >/dev/null 2>&1
./catemu -n $B/serial-240.nv --new-disk $B/serial-240.edsk --serial-delay 10 \
    --script scripts/serial-receive.script --headless 4000 >/dev/null 2>&1
if grep -a -q -F "Received over RS-232 by catemu." $B/serial-240.edsk; then
    echo "serial test (240): text received over RS-232 into the document OK"
else
    echo "serial test (240): FAIL - received text not found in the saved document"; fail=1
fi

rm -f $B/serial-174.nv
cp disks/catterm.edsk $B/catterm-174.edsk
./catemu --romset 174 -n $B/serial-174.nv --script scripts/serial-setup.script --headless 2000 >/dev/null 2>&1
./catemu --romset 174 -n $B/serial-174.nv -d $B/catterm-174.edsk --wp \
    --script scripts/catterm-serial.script --headless 2000 > $B/catterm-174.out 2>/dev/null
if grep -a -q -F "catterm sends this" $B/catterm-174.out; then
    echo "serial test (174): catterm sent the typed text over RS-232 OK"
else
    echo "serial test (174): FAIL - typed text didn't come out of the serial port"; fail=1
fi
exit $fail
