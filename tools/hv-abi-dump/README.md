# hv-abi-dump

Collects the private Hypervisor.framework / Virtualization.framework ABI details and
the kernel `hv_*` symbols from a Mac, for RyzenHV work (Tahoe ABI diff, the Virtualization.framework
traps). Run it on the Hackintosh as your normal user:

    tools/hv-abi-dump/hv-abi-dump.sh

It is read-only: no sudo, no system changes. It writes `~/hv-abi-dump-<timestamp>/`
and `~/hv-abi-dump-<timestamp>.tar.gz`, and prints the tarball path at the end.
Each section keeps going if a command fails; errors appear in the file as `[exit N]`.

Files: `system.txt`, `hypervisor-disasm.txt`, `hypervisor-symtab.txt`,
`virtualization.txt`, `kernel.txt`, `clients.txt`, `kext.txt`.

Needs the Xcode Command Line Tools (clang and lldb). The probe is x86_64, so the lldb
part only runs on an x86_64 Mac. On other hosts the script warns and skips it.

Privacy: no serial numbers and no hostname are collected. Paths in the output include
the user's home directory name (for example the Android emulator path).

`disasm.py` is the lldb helper (`hvdump-disasm`, `hvdump-syms`). Load it by hand with
`command script import tools/hv-abi-dump/disasm.py` in an lldb session that has the
probe running.
