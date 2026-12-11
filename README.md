# RyzenHV

## Warning: LLM-generated code

This is LLM slop. This minimal fork was written with Claude Opus 5.5 (Anthropic) under human direction and has been tested on one machine only. The original project it is based on also appears to be AI-written. RyzenHV is a kernel extension, so a bug can panic the machine. Review the code before you trust it with work you care about.

RyzenHV is a kernel extension that lets an AMD Ryzen Hackintosh run apps built on Apple's Hypervisor.framework and
Virtualization.framework. Apple ships these frameworks for Macs with Intel VT-x. On a Ryzen the kernel has no hypervisor
provider, `kern.hv_support` stays 0, and apps such as QEMU, the Android Emulator or Docker Desktop refuse to start.

RyzenHV registers with the kernel in place of Apple's AppleHV and implements the same interface on AMD-V (SVM). The
unmodified frameworks and the apps built on them then run. Nothing is patched, no library is injected into apps, and there
is no installer app or launch daemon.

The kext is experimental. A bug in kernel code is a kernel panic, so keep a working EFI without the kext on a second boot
entry.

## Status

Tested on 2026-12-11 with macOS 26.7.3 (Tahoe), a Ryzen 5 3600 and OpenCore.

| Software | Result | Notes |
|---|---|---|
| Docker Desktop 4.102 | works | Virtualization.framework engine |
| Podman 5.8 | works | `podman machine` with the applehv provider |
| Android Emulator 37.3 | works | API 35 x86_64 image |
| Virtualization.framework | works | a Linux guest boots (`tools/vz-probe`) |
| UTM | works | Windows 98 guest on the QEMU backend |
| VirtualBox | not tested | it does not use Hypervisor.framework: it loads its own kernel driver that runs AMD-V directly, which may conflict with RyzenHV owning SVM |
| Parallels Desktop, Docker Desktop HyperKit engine | not supported | both check the host CPU vendor themselves, and only patching the application could get past that |

## What changed from the original

RyzenHV started as a fork of [ryzen-hypervisor.framework](https://github.com/OverlordDev/ryzen-hypervisor.framework) by OverlordDev and is maintained separately; the lists below show what this fork removed and added.
The fork keeps the kernel side and drops the rest.

Removed:

- the injected shim library and the in-memory patching of applications
- the manager app and the launch daemon
- the Docker, Parallels and other application-specific scripts
- release bundling (the bundled QEMU and its license files)
- VM creation through the IOUserClient, and the debug tools built on it

Added or changed:

- the kext registers as the hypervisor provider and sets `kern.hv_support` by default
- the entitlement check works the way Apple's AppleHV does it (`rhv_entitlement`)
- the same CPUID filter applies to every client
- VMCALL emulation for Windows guests: the #UD raised by `0F 01 C1` is reported as a VMCALL exit
- Tahoe (macOS 26) support
- a smaller diagnostics interface (`rhv-info`) that creates no VMs

## Requirements

- An AMD Ryzen with SVM (AMD-V) and nested page tables (NPT). Enable SVM in the BIOS. If it is off, `rhv-info` reports
  `disabledByBios=1`, and the kext cannot change that.
- OpenCore as the boot loader, with a second entry that boots without the kext.
- The Xcode command line tools, to build.

## Install

Just install the kext into the EFI partition.

1. Build (see Building below) or download a pre-built version from [Releases](https://github.com/mrrfv/ryzen-hypervisor.framework/releases).
2. Copy the script into `EFI/OC/Kexts` manually or using `./scripts/install-to-efi.sh <EFI mount point>`. The script puts the kext
   into `EFI/OC/Kexts` and moves any older copy aside, but does not edit `config.plist`.
3. Add the kext once under Kernel > Add:

   | Field | Value |
   |---|---|
   | Arch | Any |
   | BundlePath | RyzenHV.kext |
   | ExecutablePath | Contents/MacOS/RyzenHV |
   | PlistPath | Contents/Info.plist |
   | MinKernel | 25.0.0 (macOS 26) |
   | MaxKernel | empty |
   | Enabled | true |
   | Comment | RyzenHV |

4. Boot and run `rhv-info`. The first-boot checks are in [docs/RYZENTOSH.md](docs/RYZENTOSH.md).

## Boot-args (optional)

Set them in `Misc > Boot > boot-args`. Each default applies when the boot-arg is absent.

| Boot-arg | Default | Meaning |
|---|---|---|
| `-rhv_off` | off | emergency switch: the kext loads and does nothing |
| `rhv_enable_svm=0` | on | do not enable SVM; the kext only reads the CPUs |
| `rhv_hv=0` | on | do not register as the hypervisor provider; AppleHV keeps its place |
| `rhv_tpr_shadow=0` | on | do not offer the TPR shadow to clients |
| `rhv_entitlement=0\|1\|2` | 2 | entitlement check: 0 none, 1 log only, 2 refuse callers without `com.apple.security.hypervisor` or `com.apple.vm.hypervisor` |
| `rhv_loglevel=N` | 3 | kernel log level, 0 (none) to 5 (trace) |
| `rhv_allow_users=1` | off | lets the local console user run the diagnostics that change state (otherwise root only) |

## Building

```bash
make test     # host unit tests, run on any Mac
make kext     # build/RyzenHV.kext, cross-compiled for x86_64
make tools    # build/rhv-info and build/hvf-smoke
make all      # tools and kext
make clean
```

`make kext` also checks the kext's imported symbols against the running kernel (`scripts/check-kext-symbols.sh`).

## Tools

| Tool | Purpose |
|---|---|
| `rhv-info` | CPU and SVM state, kernel log, counters, self-test and front end state. The command list is in [docs/DEBUGGING.md](docs/DEBUGGING.md) |
| `hvf-smoke` | acceptance test on the public Hypervisor.framework API: VM and vCPU life cycle, memory, registers, MSRs, FPU state, I/O exits, interrupts from another thread, read-only mappings |
| `tools/vz-probe` | go/no-go probe for Virtualization.framework: boots a Linux guest and prints every error (see its README) |
| `tools/hv-abi-dump` | read-only collection of the Hypervisor.framework, Virtualization.framework and kernel `hv_*` ABI, and the kext state (see its README) |

## Documentation

- [docs/RYZENTOSH.md](docs/RYZENTOSH.md): BIOS, OpenCore and the first boots
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): the layers, the VMX to SVM translation and the source layout
- [docs/NATIVE.md](docs/NATIVE.md): the hv_set_traps front end, access control, CPUID filter, VMCALL and TPR shadow
- [docs/DEBUGGING.md](docs/DEBUGGING.md): logs, counters, self-test and recovery
- [docs/REVERSING.md](docs/REVERSING.md): collecting the framework ABI from Apple's binaries

## License

MIT, see [LICENSE](LICENSE). The tree contains no code from FreeBSD bhyve or Linux KVM.
