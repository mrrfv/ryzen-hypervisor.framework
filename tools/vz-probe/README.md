# vz-probe

Go/no-go probe for Apple's Virtualization.framework (VZ) on a Hackintosh where the
kext stands in for AppleHV. It answers one question: does VZ accept this machine
and boot a Linux guest? It prints every error VZ returns, so the output can be
compared with the kext's log (`rhv-info log`). Read both together.

## Build

    tools/vz-probe/build.sh                  # -> build/vz-probe (x86_64, ad-hoc signed with the virtualization entitlement)
    ARCH=arm64 OUT=/tmp/x tools/vz-probe/build.sh   # local compile test only

Works from any directory. Requires the Xcode command line tools (swiftc, codesign).

## Get a test guest

Alpine's x86_64 netboot files:

    https://dl-cdn.alpinelinux.org/alpine/latest-stable/releases/x86_64/netboot/vmlinuz-virt
    https://dl-cdn.alpinelinux.org/alpine/latest-stable/releases/x86_64/netboot/initramfs-virt

VZ on x86_64 accepts a compressed bzImage directly (tested with the Ubuntu 24.04
cloud kernel `noble-server-cloudimg-amd64-vmlinuz-generic`).

## Example commands

    build/vz-probe --kernel vmlinuz-virt --initrd initramfs-virt
    build/vz-probe --kernel vmlinux --initrd initramfs-virt --cmdline "console=hvc0 quiet" --cpus 4 --memory 2048 --seconds 30
    build/vz-probe --kernel vmlinux --disk disk.img

Guest console goes to stdout; all `vz-probe:` messages go to stderr, so
`build/vz-probe ... > console.txt` captures only the guest. stdin is put in raw
mode while the VM runs, and Ctrl-C stops the probe (it is not forwarded to the
guest).

## Exit codes

| code | meaning |
|------|---------|
| 0 | guest booted and stopped cleanly, or `--seconds` elapsed |
| 1 | `VZVirtualMachine.isSupported` is false |
| 2 | configuration rejected: `validate()` failed or the disk could not be attached |
| 3 | `start` failed (full NSError printed) |
| 4 | error while running (`didStopWithError`, error state, or stop failure) |
| 64 | bad arguments or a missing input file; VZ was not reached |

The tool prints the macOS version, `isSupported`, `kern.hv_support` and
`machdep.cpu.brand_string` first, so a failure can be read against the host state.
