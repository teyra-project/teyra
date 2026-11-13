#!/bin/sh
set -eu

task_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build_dir="$task_dir/build/server-tls-qemu"
qemu=/opt/homebrew/bin/qemu-system-aarch64
firmware=/opt/homebrew/share/qemu/edk2-aarch64-code.fd

exec "$qemu" \
  -machine virt,accel=hvf \
  -cpu host \
  -m 2048 \
  -smp 2 \
  -display none \
  -monitor none \
  -serial "file:$build_dir/serial.log" \
  -drive "if=pflash,format=raw,readonly=on,file=$firmware" \
  -drive "if=pflash,format=raw,file=$build_dir/edk2-arm-vars.fd" \
  -drive "if=none,file=$build_dir/guest-overlay.qcow2,format=qcow2,id=system" \
  -device virtio-blk-device,drive=system \
  -drive "if=none,file=$build_dir/tls-fixture.iso,format=raw,media=cdrom,id=tlsfixture" \
  -device virtio-blk-device,drive=tlsfixture \
  -drive "if=none,file=$build_dir/configdrive.iso,format=raw,media=cdrom,id=configdrive" \
  -device virtio-blk-device,drive=configdrive \
  -netdev user,id=net0 \
  -device virtio-net-device,netdev=net0
