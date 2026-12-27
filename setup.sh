#!/bin/sh
# Gets cheviman's segasonic-port, version 1.5.0, and makes it ready for a big-endian machine.  Run once:  sh setup.sh
set -e
cd "$(dirname "$0")"
D=third_party/segasonic-port
if [ -d "$D" ]; then echo "$D is already here. Delete it to start again."; exit 0; fi
mkdir -p third_party
git -c advice.detachedHead=false clone --depth 1 -b v1.5.0 https://github.com/cheviman/segasonic-port "$D"
git -C "$D" apply ../../patches/segasonic-port-1.5.0-bigendian.patch
echo "Ready. Now run: make"
