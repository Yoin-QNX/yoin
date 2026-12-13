#!/bin/sh
# Use the SDP multiboot image with a serial console and an isolated virtual NIC.
set -eu
cd "${QNX_VM_DIR:-"$HOME/afterreply-vm"}"
exec qemu-system-x86_64 -accel kvm -cpu host -smp 2 -m 1024M \
    -kernel output/ifs.bin \
    -drive file=output/disk-qemu.vmdk,format=vmdk,if=ide,snapshot=on \
    -netdev user,id=net0,restrict=on,ipv6=off -device virtio-net-pci,netdev=net0 \
    -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
    -display none -serial mon:stdio -no-reboot
