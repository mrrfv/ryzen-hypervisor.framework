# Debugging

A bug in kernel code shows up as a panic or a hang, with no stack trace to step through. The kext therefore has its own log, counters, a self-test
and an emergency switch. This page explains how to use them. The boot-args are listed in the [README](../README.md#boot-args).

## If booting is broken

1. Boot the fallback EFI (without the kext), or add `-rhv_off` to the boot-args in the OpenCore menu.
2. After booting, run `./tools/hv-abi-dump/hv-abi-dump.sh`. It is read-only and writes a tarball into your home directory.
   It collects the system state, the kext's `rhv-info` output and log, and the last kernel panic.
3. If the panic was not visible, add `-v keepsyms=1 debug=0x100` to the boot-args, boot again, and photograph the screen.
   Without `debug=0x100` the kernel reboots right after a panic, and the text has no time to appear.
4. Send the tarball and the photo. The last log lines before the panic show where it failed.

### OpenCore prints `Prelinked injection RyzenHV.kext - Invalid Parameter`

The kext was not injected, so the macOS log has no `RyzenHV` line either. The OpenCore log is written to the root of the EFI
partition as `opencore-YYYY-MM-DD-HHMMSS.txt` (enable it with `Misc > Debug > Target`). The usual cause is a kext that imports
a symbol the kernel does not export. `scripts/check-kext-symbols.sh` compares the kext's imports with the running kernel:

```bash
./scripts/check-kext-symbols.sh build/RyzenHV.kext
```

Run it again after every macOS update. It has caught one such symbol before: `ml_get_max_cpus` does not exist in the
Sequoia kernel, and OpenCore rejected the kext because of it.

### The machine reboots right after booting

Add `-v keepsyms=1 debug=0x100` to the boot-args. Read the panic text on the screen, or look in the log after the next boot:

```bash
log show --last boot --predicate 'eventMessage CONTAINS "RyzenHV"'
```

Boot the fallback EFI without the kext if the boot keeps failing. Keep the test EFI on a USB stick.

## Logs

The kext writes to its own 64 KiB ring buffer. The buffer can be read without `log show`, and it is not lost when the system
log overflows. The important lines are also copied to the system log.

```bash
rhv-info log          # the whole buffer
rhv-info log -f       # follow it, like tail -f
sudo rhv-info level 5 # change the level without a reboot
```

Each line has this form:

```
[   12.345678] I cpu3 SVM enabled on 16 CPUs
 ^ seconds      ^ level (E W I D T)   ^ number of the CPU that made the call
```

If the ring wrapped before the buffer was read, `rhv-info log` prints how many bytes were lost.

### Rules for kext code

- Do not log inside `mp_rendezvous` or any other context with interrupts disabled. Store the results in arrays and print them
  afterwards.
- Before an operation that can bring the kernel down, use `RHV_SYNC(...)`. The line goes straight to IOLog, so the last such
  line before a panic shows where it failed.
- `RHV_ASSERT(cond)` does not panic. It writes an error to the log and increments the `assertFailures` counter.

## Counters

```bash
rhv-info stats
```

The counters show whether a code path ran at all. The ones to watch are `enableCpusOk`, `enableFailures`, `sleepEvents`,
`wakeEvents`, `assertFailures`, `vmCreates`, `vmRuns`, `vmExits` (every exit, including host interrupts),
`vmInvalidExits` (VMRUN rejected the VMCB) and `vmFpuMismatches` (must stay 0).

## SVM self-test

```bash
sudo rhv-info selftest
rhv-info log | tail
```

For every CPU the self-test reads `EFER` and `VM_HSAVE_PA` and compares them with what was written. A good result is
`selftest: N of N CPUs ok`. A mismatch is logged as `selftest cpu N: MISMATCH ...`.

## Sleep and wake

SVM is turned off before sleep (`sleep: turning SVM off`) and on again after wake (`wake: SVM re-enabled on N CPUs`).
To check, put the Mac to sleep and wake it, then run `rhv-info stats` (`sleepEvents` and `wakeEvents` must have grown) and
`sudo rhv-info selftest`. This has not been verified on hardware yet.

## rhv-info reference

| Command | Purpose |
|---|---|
| `rhv-info` or `rhv-info info` | CPU and SVM state |
| `rhv-info log [-f]` | kernel log ring, `-f` follows it |
| `rhv-info stats` | event counters |
| `rhv-info level <0-5>` | log level, without a reboot (root) |
| `rhv-info selftest` | EFER and VM_HSAVE_PA on every CPU (root) |
| `rhv-info hv [status]` | front end state |
| `rhv-info hv tpr 0\|1` | TPR shadow for the VMs created afterwards (root) |
| `rhv-info hv rescan` | bring up CPUs that came online after start (root) |

Users other than root can run the read-only commands. With `rhv_allow_users=1` the local console user can run the others.

## Fast iteration

```bash
make kext tools
./scripts/install-to-efi.sh <EFI mount point>
# reboot from the test EFI
```

Keep the test EFI on a USB stick and a fallback entry ready.
