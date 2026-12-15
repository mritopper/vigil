#!/usr/bin/env bash
# Boot the Vigil QNX 8.0 aarch64le image in QEMU, using the same machine, CPU and devices as
# mkqnximage's own launcher, but with user-mode networking so it needs no root and works on macOS.
#   Dashboard:  http://localhost:8080        ssh: ssh -p 2222 root@localhost  (password: root)
# Uses software emulation (TCG). Apple's HVF needs GICv3, and startup-qemu-virt asserts in gic_v3.c
# with -accel hvf, so hardware acceleration does not boot (tested with QEMU 11.1.4, SDP 8.0.0).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/image/output"
QEMU="${QEMU:-/opt/homebrew/bin/qemu-system-aarch64}"
HTTP_PORT="${HTTP_PORT:-8080}"
SSH_PORT="${SSH_PORT:-2222}"

pick() { for p in "$@"; do for f in $p; do [ -f "$f" ] && { echo "$f"; return; }; done; done; }
IFS_IMG="$(pick "$OUT/ifs*.bin" "$OUT/*ifs*")"
DISK="$(pick "$OUT/disk-qemu*" "$OUT/*.qcow2" "$OUT/*.img" "$OUT/*.vmdk" "$OUT/disk*")"
[ -n "$IFS_IMG" ] || { echo "no IFS found in $OUT (build the image first)" >&2; ls "$OUT" >&2; exit 1; }
[ -n "$DISK" ]    || { echo "no disk image found in $OUT" >&2; ls "$OUT" >&2; exit 1; }
case "$DISK" in *.qcow2) FMT=qcow2;; *.vmdk) FMT=vmdk;; *) FMT=raw;; esac

echo "IFS:  $IFS_IMG"; echo "disk: $DISK ($FMT)"
exec "$QEMU" \
  -machine virt-7.2 -accel tcg,thread=multi -cpu cortex-a76 -smp 4 -m 1G \
  -kernel "$IFS_IMG" \
  -drive file="$DISK",if=none,id=d0,format=$FMT -device virtio-blk-device,drive=d0 \
  -netdev user,id=n0,hostfwd=tcp::$HTTP_PORT-:8080,hostfwd=tcp::$SSH_PORT-:22 \
  -device virtio-net-device,netdev=n0 \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-device,rng=rng0 \
  -nographic "$@"
