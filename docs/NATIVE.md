# The hv_set_traps front end

The kext is the hypervisor provider that Hypervisor.framework talks to. xnu offers a provider interface (`hv_support_kext`,
`hv_set_traps`), and a kext that registers with it takes the place of AppleHV. The unmodified framework then calls the kext's
trap table directly. No shim, no wrapper and no patched application are involved.

This page describes the front end: `kext/Source/HvFrontend.cpp`, `HvFrontend.hpp` and `RyzenHV.cpp`. The SVM core it drives
is in `kext/Source/SVM.*`, `Vm.*` and `VmxMap.hpp`, and it is described in [ARCHITECTURE.md](ARCHITECTURE.md).

## Registration and defaults

- Without boot-args the kext enables SVM on every CPU. It registers the front end only if SVM is really on. Otherwise AppleHV
  keeps its place: on an Intel Mac, or with SVM disabled in the firmware.
- `rhv_hv=0` keeps the front end out. `-rhv_off` makes the kext do nothing at all.
- At start the kext sets `kern.hv_support` to 1. It finds the kernel's variable by decoding the code address that
  `hv_get_support()` returns, and it checks the write through `sysctlbyname` before and after. If the check fails, the old
  value is put back and the address is refused.
- On macOS 26 the other CPUs may not be online yet when the kext starts. `svm::rescan()` then runs a rendezvous again, probes
  the late CPUs and turns SVM on for them. It runs when a VM or vCPU is created, and from `VmRun` when a CPU was never seen.
  `rhv-info hv rescan` runs it by hand.

## Access control

Every client is checked the same way. `vm_create` reads the caller's entitlement and logs the result:

| `rhv_entitlement` | Behaviour |
|---|---|
| `0` | no check |
| `1` | log only: the log says which entitlement the caller holds (`com.apple.security.hypervisor`, the legacy `com.apple.vm.hypervisor`, or none) |
| `2` (default) | enforce: a caller with neither entitlement is refused with `HV_DENIED` |

The default enforces, like Apple's driver. The tested clients all hold `com.apple.security.hypervisor`: UTM's QEMU helper,
the Android Emulator and Apple's Virtualization.framework VM service, which Docker Desktop and Podman go through. A self-built
tool needs that entitlement in its code signature (an ad-hoc signature is enough, see `tools/hvf-smoke`).

## CPUID

A filter on the way back into the guest hides the features that the SVM core cannot virtualize. It applies to every client:

- Leaf 7, ECX bits 3 and 4: PKU and OSPKE. A Linux guest that sees PKU sets CR4.PKE anyway and then fails every signal frame,
  because the core does not back PKRU.
- Leaf 0x80000001, ECX: SVM, TopologyExtensions, the AMD performance-counter extensions, PerfTsc and MONITORX/MWAITX.
- Leaf 0x80000008, EBX: the AMD speculation-control enumeration (IBPB, IBRS, SSBD), which the core does not virtualize.

The hypervisor bit, the 0x4000xxxx leaves, leaf 4 and the topology are passed through unchanged.

## VMCALL

AMD has no VMCALL. The guest's `0F 01 C1` raises #UD. The kext always intercepts #UD and reads the bytes at CS:RIP, through
the page-table walker in `kext/Source/vmm/GuestMem.hpp`. If the bytes are `0F 01 C1`, the exit reaches the client as VMX
exit reason 18 with instruction length 3, as it does on Intel. Any other #UD is reported to the client when its exception
bitmap asks for it. Otherwise the guest gets the #UD back.

## TPR shadow

Guests change their interrupt priority through CR8 all the time. Without the VMX "use TPR shadow" control each such access is
a VM exit, so a Windows boot causes mostly exits. The kext offers the control to every client (VMX capability bit 21 of the
primary processor controls). It keeps the guest's CR8 in the core's `V_TPR`, and the client reads and writes it as
`HV_X86_TPR`: a `>>4` into `V_TPR` and a `<<4` out.

`rhv_tpr_shadow=0` turns the control off at boot. `rhv-info hv tpr 0` turns it off for the VMs created afterwards. The VMX
control limits (the bits that must be 1 and those that may be 1) are reported through thread trap 12, as
`hv_vmx_read_capability` expects.

## No in-kernel APIC

The kext does not implement the in-kernel APIC (`HV_VM_ACCEL_APIC`). None of the clients in the README needs it: Docker
Desktop and Podman work without it on the test hardware.

## Known limits

- The Tahoe test covered the clients listed in the README. Sleep and wake, and long soak runs (many hours of Docker builds and
  a Windows guest, many VM create and destroy cycles), have not been tested.
- The kext starts before the other CPUs are online, so `rhv-info` reports one CPU until the first VM is created. The first
  `hv_vm_create` enables SVM on the rest (`rhv-info hv rescan` does the same by hand).
- The deadline of `hv_vcpu_run_until` is not honoured yet (thread trap 1). The `hv_vm_space_*` calls are not offered.
- Two races are not closed: between `hv_vm_map` and `hv_vm_destroy` from two threads of one process, and a stale vCPU target
  after `exec()` with a live VM.
- Keep a working EFI without the kext. A kernel extension that panics needs a way back.

## Going back

Add `-rhv_off` to the boot-args and reboot: the kext loads and does nothing. Or boot the fallback EFI without the kext.
