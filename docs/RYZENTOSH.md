# Ryzentosh: preparation, booting and first checks

This is for an AMD Ryzen running macOS 26 Tahoe, booted by OpenCore. Use a **USB stick with its own EFI** for the first boots.

## 0. Safety net

A bug in a kernel extension can stop the kernel at boot.

- Keep a copy of the `EFI/` folder from the internal EFI partition on the USB stick.
- Keep a second OpenCore entry (a second `config.plist`, or a profile) that does **not** load `RyzenHV.kext`.
- Start with the test EFI on the stick. Move to the internal disk only after the checks in section 4 pass.
- Have the `-rhv_off` boot-arg ready in the OpenCore menu for the first boots.

## 1. BIOS

Enable SVM (AMD-V). On laptops the option is often called `SVM Mode` and can sit in an advanced menu. If there is no such
option, `rhv-info` reports `disabledByBios=1`, and the kext cannot change that.

## 2. Building

```bash
make test         # the pure logic, must pass
make kext tools   # needs the Xcode command line tools
```

## 3. Installing into OpenCore

```bash
./scripts/install-to-efi.sh <EFI mount point>    # the mounted EFI partition of the test stick
```

The script copies `build/RyzenHV.kext` to `EFI/OC/Kexts/RyzenHV.kext`. An earlier copy is kept beside it as
`RyzenHV.kext.bak-<timestamp>`, which OpenCore ignores. The script does not edit `config.plist`.

Add the kext under **Kernel > Add** once:

| Field | Value |
|---|---|
| Arch | Any |
| BundlePath | RyzenHV.kext |
| Comment | RyzenHV |
| Enabled | true |
| ExecutablePath | Contents/MacOS/RyzenHV |
| MinKernel / MaxKernel | 25.0.0 / empty (kernel 25 is macOS 26) |
| PlistPath | Contents/Info.plist |

The kext has no dependency on Lilu or any other kext.

## 4. First checks

Boot from the test EFI, then run:

```bash
rhv-info
rhv-info log
sudo rhv-info selftest
sysctl kern.hv_support
```

`rhv-info` shows the CPU and SVM state. The kext enables SVM on every CPU at start (`rhv_enable_svm=0` turns that off). The log
should contain a line with `svm=1 disabledByBios=0`, followed by `SVM enabled on N CPUs`. The self-test checks EFER
and `VM_HSAVE_PA` on every CPU. `kern.hv_support` must print **1**.

How to read the output:

| Output | Meaning |
|---|---|
| `SVM: NOT supported` | the CPU or firmware does not show SVM; check that CPUID does not mask it |
| `disabledByBios=1` | enable SVM in the BIOS |
| `NPT` not available | without nested paging the kext cannot run VMs |
| `SVM is usable on only N of M CPUs, refusing to enable` | not every CPU is online or usable, so the kext enables nothing. `rhv-info hv rescan` retries the late CPUs |
| `boot-arg -rhv_off present, not starting` in the system log | the emergency switch is set, and the kext did nothing |

## 5. Ryzentosh specifics

CPUID spoofing: the AMD Vanilla patches make macOS believe that an Intel CPU is installed. The kext reads CPUID directly, so
it sees the real AMD CPU. `rhv-info` should report an AMD family, for example `family=0x19`.

Sleep and wake: the SVM state is lost in S3, so the kext turns SVM off before sleep and on again after wake. This is not
verified on hardware yet. After a sleep, check `rhv-info stats` and `sudo rhv-info selftest`.

Unloading: the kext's stop path calls `disableAll()`, but an OpenCore-loaded kext cannot normally be unloaded. To reset,
reboot.
