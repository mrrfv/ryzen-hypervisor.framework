# Reverse engineering the Hypervisor.framework ABI

The goal is to know exactly which private calls the framework makes into the kernel. Those calls are the `hv_set_traps`
trap table that the front end answers, and the Virtualization.framework traps the front end does not answer yet. The results
feed into the front end (`kext/Source/HvFrontend.cpp`) and into the list of missing traps in
[history/MINIMAL-PLAN.md](history/MINIMAL-PLAN.md).

`tools/hv-abi-dump/` collects most of this from a running Hackintosh in one tarball. It is read-only and needs no sudo.
Run it first. The steps below cover what it does not collect.

The paths and commands below may differ on your macOS version. Check them on the machine.

## What to extract

On macOS 11 and later the frameworks are not separate files. They live in the dyld shared cache. On Intel Sequoia the cache is
usually here:

```bash
ls /System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/
```

Look for a file such as `dyld_shared_cache_x86_64h`. It can be extracted with `dyld-shared-cache-extractor` or `ipsw dyld
extract`, which are installed separately and are not part of macOS:

```bash
mkdir -p reversing/dsc
dyld-shared-cache-extractor /System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_x86_64h reversing/dsc
```

The binary needed is `.../System/Library/Frameworks/Hypervisor.framework/Versions/A/Hypervisor`. The `reversing/` folder is
in `.gitignore`. Apple binaries are not committed to the repository.

## What to look at

1. `nm` and `otool -tV`: the list of `_hv_*` exports and where they jump to.
2. A disassembler (Ghidra or Hopper): how `hv_vm_create` and `hv_vcpu_run` reach the kernel, meaning the task and thread
   traps, the slice sizes and the info blocks they pass. The front end answers exactly these calls.
3. The structures passed into the kernel (sizes and offsets) and the return codes.
4. The kernel: the Kernel Debug Kit for your build, if it is available, or `nm` on the kernel, searching for symbols with
   `hv`. This gives the name of the implementation on the kernel side.

## What to record

Write the findings into `docs/reversing-notes/<macos-build>.md`, without pieces of binaries: the list of calls, the signatures,
the trap and syscall numbers, the macOS version, and what changed from the previous version.

## Legal note

Studying an interface for compatibility on your own hardware is usually permissible. Do not copy Apple's code into the project,
and do not publish extracted binaries. For an assessment that applies in your jurisdiction, ask a lawyer.
