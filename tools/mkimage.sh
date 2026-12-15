#!/usr/bin/env bash
# Build a QNX 8.0 aarch64le QEMU system image containing Vigil.
# Runs INSIDE the SDP environment:   tools/qnxenv tools/mkimage.sh
#   - binaries  -> /data/vigil/{sentinel,vitalsd,guardian,copilot,gateway}
#   - dashboard -> /data/vigil/web/
#   - post_start.custom launches the sentinel (as root) at the end of boot.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARCH="${ARCH:-aarch64le}"
BIN="$ROOT/build/qnx-$ARCH"
IMG="$ROOT/image"
PLATFORM="${VIGIL_PLATFORM:-QNX 8.0 · QEMU $ARCH}"

for b in sentinel vitalsd guardian copilot gateway; do
  [ -x "$BIN/$b" ] || { echo "missing $BIN/$b — run: make qnx" >&2; exit 1; }
done

mkdir -p "$IMG/local/snippets"
cd "$IMG"

# Files for the data partition (mkqnx6fsimg buildfile format: [attrs] target=host).
{
  for b in sentinel vitalsd guardian copilot gateway; do
    echo "[uid=0 gid=0 perms=0755] vigil/$b=$BIN/$b"
  done
  for f in "$ROOT"/web/*; do
    echo "[uid=0 gid=0 perms=0644] vigil/web/$(basename "$f")=$f"
  done
} > local/snippets/data_files.custom

# Started at the end of boot by post_startup.sh (ksh).
cat > local/snippets/post_start.custom <<SH
# --- Vigil: mixed-criticality bedside monitor ---
export VIGIL_PLATFORM="$PLATFORM"
/data/vigil/sentinel /data/vigil /data/vigil/web > /data/vigil/vigil.log 2>&1 &
SH

# SSH_IDENT=<public key> bakes a key in so you can log in without the default password.
mkqnximage --noprompt --type=qemu --arch="$ARCH" --hostname=vigil --cpu=4 --ram=1G \
  --ip=dhcp --ssh-ident="${SSH_IDENT:-none}" --build
echo
echo "Image built in $IMG/output. Run it with tools/run-qemu.sh (macOS or Linux)."
