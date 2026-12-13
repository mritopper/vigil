#!/usr/bin/env bash
# Boot the Vigil QNX 8.0 aarch64le image with native macOS QEMU (Apple Silicon: HVF acceleration).
# The image is built in the x86_64 container (tools/qnxenv tools/mkimage.sh); QEMU runs on the Mac
# at native speed instead of being emulated twice (Rosetta + TCG).
#   Dashboard:  http://localhost:8080        ssh: ssh -p 2222 root@localhost  (password: root)
#   ACCEL=tcg tools/run-qemu.sh   to fall back to software emulation.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/image/output"
QEMU="${QEMU:-/opt/homebrew/bin/qemu-system-aarch64}"
ACCEL="${ACCEL:-hvf}"
HTTP_PORT="${HTTP_PORT:-8080}"
SSH_PORT="${SSH_PORT:-2222}"

pick() { for p in "$@"; do for f in $p; do [ -f "$f" ] && { echo "$f"; return; }; done; done; }
IFS_IMG="$(pick "$OUT/ifs*.bin" "$OUT/*ifs*")"
DISK="$(pick "$OUT/disk-qemu*" "$OUT/*.qcow2" "$OUT/*.img" "$OUT/*.vmdk" "$OUT/disk*")"
[ -n "$IFS_IMG" ] || { echo "no IFS found in $OUT (build the image first)" >&2; ls "$OUT" >&2; exit 1; }
[ -n "$DISK" ]    || { echo "no disk image found in $OUT" >&2; ls "$OUT" >&2; exit 1; }
case "$DISK" in *.qcow2) FMT=qcow2;; *.vmdk) FMT=vmdk;; *) FMT=raw;; esac

if [ "$ACCEL" = hvf ]; then CPU=host; GIC=3; else CPU=cortex-a57; GIC=3; fi
echo "IFS:  $IFS_IMG"; echo "disk: $DISK ($FMT)   accel: $ACCEL"
exec "$QEMU" \
  -machine virt,gic-version=$GIC -accel "$ACCEL" -cpu $CPU -smp 4 -m 1G \
  -kernel "$IFS_IMG" \
  -drive file="$DISK",if=none,id=d0,format=$FMT -device virtio-blk-device,drive=d0 \
  -netdev user,id=n0,hostfwd=tcp::$HTTP_PORT-:8080,hostfwd=tcp::$SSH_PORT-:22 \
  -device virtio-net-device,netdev=n0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-device,rng=rng0 \
  -nographic
