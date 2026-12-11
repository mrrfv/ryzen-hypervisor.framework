# Architecture

## Layers

```
 application (QEMU, Android Emulator, Docker Desktop, ...)
        │  hv_vm_create, hv_vcpu_run, hv_vmx_vcpu_read_vmcs, ...
        ▼
 Hypervisor.framework (unmodified, Apple's)
        │  xnu hv_set_traps (the provider interface AppleHV uses)
        ▼
 ┌─────────────────────────────── front end (kext/Source/HvFrontend.*) ─────────┐
 │ trap table: VM and vCPU life cycle, register and VMCS cache, memory mapping, │
 │ run traps, CPUID filter, TPR shadow, entitlement check                       │
 └──────────────────────────────────────┬──────────────────────────────────────┘
                                        ▼
 ┌─────────────────────────────── core (kext) ─────────────────────────────────┐
 │ translation of VMCS fields and VMX exit reasons  ⇄  VMCB and SVM exit codes │
 │ VM / vCPU: life cycle, registers, interrupts                                │
 │ memory: hv_vm_map  →  nested page tables (NPT)                              │
 │ SVM primitives: EFER.SVME, VM_HSAVE_PA, VMRUN/VMSAVE/VMLOAD, ASID           │
 └─────────────────────────────────────────────────────────────────────────────┘

 IOUserClient (RyzenHVUserClient.*): diagnostics only, beside the front end
```

The front end is the only route for VMs. The core knows only VMX-shaped requests and SVM, and it does not depend on the
framework. The IOUserClient creates no VMs, so the access check happens in one place. The front end is described in
[NATIVE.md](NATIVE.md).

## VMX to SVM

Hypervisor.framework's API is VMX-shaped. Clients read and write VMCS fields by their numeric encodings and expect VMX
exit reasons. The core therefore emulates a VMCS on top of a VMCB.

The SVM exit codes are defined in `kext/Source/VMCB.hpp`, and the mapping is in `kext/Source/VmxMap.hpp`:

| Event | VMX exit reason | SVM exit code |
|---|---|---|
| external interrupt | 1 | 0x60 (INTR) |
| CPUID | 10 | 0x72 |
| HLT | 12 | 0x78 |
| I/O instruction | 30 | 0x7B |
| RDMSR / WRMSR | 31 / 32 | 0x7C (one exit, told apart by EXITINFO1) |
| EPT violation / NPT fault | 48 | 0x400 (NPF) |
| VMCALL (`0F 01 C1` raises #UD on AMD) | 18 | 0x46 (#UD), recognised by its bytes |

The differences that matter:

- The VMCS is reached through `vmread` and `vmwrite`. The VMCB is an ordinary structure in memory, and the segment attribute
  formats differ.
- SVM has no VMX preemption timer. The host implements the timer.
- EPT and NPT have different entry formats, permission bits and violation qualifications.
- The core chooses the intercepts: the MSR and I/O bitmaps and the VMCB intercept bits.
- The VMX capability MSRs that `hv_vmx_read_capability` reports are built from what the SVM core supports.

## Decisions

- A kext, not DriverKit: VMRUN and the MSRs need ring 0.
- The kext is loaded through OpenCore (Kernel > Add) and is not signed.
- SVM is enabled at start unless `rhv_enable_svm=0` is given. `-rhv_off` is the emergency switch.
- The kext sets `kern.hv_support` itself. No user-space helper runs.
- The kext-to-userland ABI is in `include/RyzenHVShared.h`. A change to a struct or a selector needs a bump of
  `RHV_ABI_VERSION` (13 now).
- Pure logic goes into headers that `make test` builds on the host with ASan and UBSan. Kernel code uses no floating point,
  no STL, no exceptions or RTTI, and no allocation in the VMRUN path.

## Source layout

```
kext/Source/            SVM core (SVM.*), VMCS/VMCB translation (Vm.*, VmxMap.hpp, VMCB.hpp), NPT (Npt.hpp),
                        the front end (HvFrontend.*), the IOUserClient (RyzenHVUserClient.*), the log (Log.*),
                        the VMRUN stub (SvmRun.S)
kext/Source/vmm/        guest page-table walker, used for the VMCALL check (GuestMem.hpp)
include/                RyzenHVShared.h (ABI shared by the kext and the tools), RHVRing.h (the log ring)
tools/                  rhv-info, hvf-smoke, vz-probe, hv-abi-dump
scripts/                install-to-efi.sh, check-kext-symbols.sh, gen-vmcs-fields.py
tests/                  host unit tests, run by make test
docs/                   this directory; history/ holds the minimal fork's plan and execution log
```

## References

- AMD64 Architecture Programmer's Manual, Vol. 2, chapter 15 (Secure Virtual Machine)
- Intel SDM, Vol. 3, chapters 23 to 28 (VMX): the behaviour that is emulated
- Linux KVM, `arch/x86/kvm/svm/` (GPL): read as a reference only, not copied
