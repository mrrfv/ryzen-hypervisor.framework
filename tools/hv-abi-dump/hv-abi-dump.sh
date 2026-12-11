#!/bin/bash
# hv-abi-dump.sh: collect the private Hypervisor.framework and Virtualization.framework
# ABI details and the kernel hv_* symbols on a Mac, for RyzenHV work.
#
# Read-only: no sudo, no system changes. Writes only ~/hv-abi-dump-<timestamp>/
# and its .tar.gz, plus a temp directory that is removed on exit.
# No serial numbers: hw.serialnumber is not read and uname is called without -n
# (no hostname).
#
# Usage: tools/hv-abi-dump/hv-abi-dump.sh
# Every section keeps going when a command fails; failures are written into the
# section file as "[exit N]" and counted in the final summary.
set -uo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
STAMP=$(date +%Y%m%d-%H%M%S)
OUT="$HOME/hv-abi-dump-$STAMP"
TARBALL="$OUT.tar.gz"
ARCH=$(uname -m)
WORK=$(mktemp -d "${TMPDIR:-/tmp}/hv-abi-dump.XXXXXX") || exit 1
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$OUT" || exit 1

CUR=""      # file the current section writes to
ERRS=0      # failed steps in the current section
RESULTS=()  # one summary line per section file

# begin FILE TITLE: start a section file
begin() {
    CUR="$OUT/$1"
    ERRS=0
    {
        printf '# %s\n' "$2"
        printf '# collected %s, host arch %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$ARCH"
    } > "$CUR"
}

# step LABEL CMD [ARG...]: run one command, append its output and exit status.
step() {
    local label=$1
    shift
    {
        printf '\n== %s\n$ %s\n' "$label" "$*"
        "$@" 2>&1
        local rc=$?
        if [ "$rc" -ne 0 ]; then
            printf '[exit %d]\n' "$rc"
            ERRS=$((ERRS + 1))
        fi
    } >> "$CUR" 2>&1
}

# finish FILE: record the section status
finish() {
    local st=ok
    if [ "$ERRS" -gt 0 ]; then
        st="partial ($ERRS failed step(s), see the file)"
    fi
    RESULTS+=("$1: $st")
}

# skip FILE REASON: section not run on purpose (not counted as a failure)
skip() {
    printf '\n[skipped: %s]\n' "$2" >> "$CUR"
    RESULTS+=("$1: skipped ($2)")
}

# find_tool NAME: prefer the Command Line Tools copy, else xcrun / PATH
find_tool() {
    local clt=/Library/Developer/CommandLineTools/usr/bin/$1
    if [ -x "$clt" ]; then
        echo "$clt"
    else
        xcrun --find "$1" 2>/dev/null || command -v "$1" 2>/dev/null
    fi
}

# ---------------------------------------------------------------- 1. system
sec_system() {
    begin system.txt "System and Hypervisor state"
    step "sw_vers" sw_vers
    step "uname (no hostname)" uname -srvm
    local k
    for k in machdep.cpu.brand_string machdep.cpu.vendor machdep.cpu.family \
             machdep.cpu.model hw.ncpu hw.memsize kern.hv_support kern.hv_vmm_present; do
        step "sysctl $k" sysctl "$k"
    done
    step "csrutil status" csrutil status
    # Read only, without sudo. Denied or unset is recorded as an error.
    step "nvram boot-args (no sudo)" nvram boot-args
    step "loaded extensions matching ryzen|hv|lilu" bash -c \
        '{ kmutil showloaded --list-only 2>&1 || kextstat 2>&1; } | grep -iE "ryzen|hv|lilu"; true'
    finish system.txt
}

# ------------------------------------------------------- 2. Hypervisor.framework
sec_hypervisor() {
    begin hypervisor-disasm.txt "Hypervisor.framework: Intel-syntax disassembly of all code symbols (lldb)"
    local clang lldb
    clang=$(find_tool clang)
    lldb=$(find_tool lldb)
    if [ -z "$clang" ] || [ -z "$lldb" ]; then
        echo "clang or lldb not found (install the Command Line Tools: xcode-select --install)" >> "$CUR"
        ERRS=$((ERRS + 1))
        finish hypervisor-disasm.txt
        return
    fi

    # Probe: links Hypervisor.framework, references hv_vm_create, never calls it.
    cat > "$WORK/probe.c" <<'EOF'
/* hv-abi-dump probe: keeps Hypervisor.framework's hv_vm_create referenced so it is
 * loaded, dlopens Virtualization.framework, and stops in hv_dump_stop for lldb.
 * Never calls any hv_* function. */
#include <dlfcn.h>
#include <stdio.h>

extern int hv_vm_create(unsigned long long flags);

__attribute__((noinline)) void hv_dump_stop(void) { __asm__ volatile("" ::: "memory"); }

int main(void) {
    static void *volatile keep;
    keep = (void *)&hv_vm_create;
    void *vz = dlopen("/System/Library/Frameworks/Virtualization.framework/Virtualization",
                      RTLD_NOW | RTLD_LOCAL);
    if (!vz) fprintf(stderr, "dlopen Virtualization: %s\n", dlerror());
    hv_dump_stop();
    return keep == NULL;
}
EOF
    local sdk
    sdk=$(xcrun --sdk macosx --show-sdk-path 2>/dev/null)
    step "compile probe (x86_64, links Hypervisor.framework)" \
        "$clang" -arch x86_64 -O0 -g ${sdk:+-isysroot "$sdk"} -o "$WORK/probe" "$WORK/probe.c" -framework Hypervisor

    if [ "$ARCH" != x86_64 ]; then
        skip hypervisor-disasm.txt "host is $ARCH; the lldb run needs an x86_64 Mac"
        return
    fi
    if [ ! -x "$WORK/probe" ]; then
        echo "probe did not compile; no lldb run" >> "$CUR"
        ERRS=$((ERRS + 1))
        finish hypervisor-disasm.txt
        return
    fi

    # Breakpoints: main, then hv_dump_stop (after the dlopen). The python helpers
    # write to $WORK; the results are copied into $OUT below.
    "$lldb" -b \
        -o "breakpoint set -n main" \
        -o "run" \
        -o "breakpoint set -n hv_dump_stop" \
        -o "continue" \
        -o "command script import \"$SCRIPT_DIR/disasm.py\"" \
        -o "hvdump-disasm \"$WORK/hv-disasm.txt\" \"$WORK/hv-symtab.txt\"" \
        -o "hvdump-syms \"$WORK/virt-hv.txt\"" \
        -o "quit" \
        "$WORK/probe" </dev/null > "$WORK/lldb.log" 2>&1
    local lrc=$?

    printf '\n== lldb batch session (exit %d)\n' "$lrc" >> "$CUR"
    if [ -s "$WORK/hv-disasm.txt" ]; then
        cat "$WORK/hv-disasm.txt" >> "$CUR"
    else
        echo "no disassembly produced; see the lldb log below" >> "$CUR"
        ERRS=$((ERRS + 1))
    fi
    if [ -s "$WORK/hv-symtab.txt" ]; then
        cp "$WORK/hv-symtab.txt" "$OUT/hypervisor-symtab.txt"
    else
        echo "no symbol table produced" > "$OUT/hypervisor-symtab.txt"
        ERRS=$((ERRS + 1))
    fi
    printf '\n== lldb log\n' >> "$CUR"
    cat "$WORK/lldb.log" >> "$CUR"
    finish hypervisor-disasm.txt
}

# ------------------------------------------- 3. Virtualization.framework
sec_virtualization() {
    begin virtualization.txt "Virtualization.framework: helper binaries (file, otool, nm, entitlements, strings) and lldb hv_ symbols"
    local fw=/System/Library/Frameworks/Virtualization.framework
    local f n=0
    if [ ! -d "$fw" ]; then
        echo "framework not found at $fw" >> "$CUR"
        ERRS=$((ERRS + 1))
    else
        # Every executable Mach-O under the framework: XPC services and helpers.
        while IFS= read -r -d '' f; do
            file -b "$f" 2>/dev/null | grep -q 'Mach-O' || continue
            n=$((n + 1))
            printf '\n##### %s\n' "$f" >> "$CUR"
            step "file" file "$f"
            step "otool -L" otool -L "$f"
            step "nm -u (all undefined symbols = imports)" nm -u "$f"
            step "nm -u filtered: _hv_" bash -c 'nm -u "$1" 2>&1 | grep "_hv_"; true' _ "$f"
            step "entitlements (XML)" sh -c 'codesign -d --entitlements - --xml "$1" 2>/dev/null' _ "$f"
            step "strings: CPU vendor / hv_support / vmx / svm" bash -c \
                'strings -a "$1" | grep -iE "GenuineIntel|AuthenticAMD|hv_support|vmx|svm"; true' _ "$f"
        done < <(find "$fw" -type f -perm -100 -print0 2>/dev/null)
        if [ "$n" -eq 0 ]; then
            echo "no executable Mach-O files found under $fw" >> "$CUR"
        fi
    fi

    printf '\n##### framework image (dyld shared cache): symbols matching hv_ or Hypervisor, via lldb\n' >> "$CUR"
    if [ -s "$WORK/virt-hv.txt" ]; then
        cat "$WORK/virt-hv.txt" >> "$CUR"
    else
        echo "not produced (lldb run skipped or Virtualization not loaded); see hypervisor-disasm.txt" >> "$CUR"
        ERRS=$((ERRS + 1))
    fi
    finish virtualization.txt
}

# ---------------------------------------------------------------- 4. kernel
sec_kernel() {
    begin kernel.txt "Kernel hv_* exports and entry points"
    local k=/System/Library/Kernels/kernel s
    if [ -f "$k" ]; then
        step "exported hv_ symbols" bash -c \
            'nm -gU "$1" 2>/dev/null | grep -E " _hv_"; true' _ "$k"
        for s in _hv_get_support _hv_set_traps _hv_set_callbacks _hv_release_traps; do
            step "otool -tV -p $s (first 40 lines)" bash -c \
                'otool -tV -p "$2" "$1" 2>&1 | head -40' _ "$k" "$s"
        done
    else
        echo "$k does not exist on this system; trying the kernel collections" >> "$CUR"
        local kc found=0
        for kc in /System/Library/KernelCollections/BootKernelExtensions.kc \
                  /System/Library/KernelCollections/SystemKernelExtensions.kc; do
            [ -f "$kc" ] || continue
            found=1
            step "exported hv_ symbols in $(basename "$kc")" bash -c \
                'nm -gU "$1" 2>/dev/null | grep -E " _hv_"; true' _ "$kc"
        done
        [ "$found" -eq 0 ] && echo "no kernel collection file found either" >> "$CUR"
        step "kmutil inspect (bundles only, no symbols)" bash -c \
            'kmutil inspect 2>&1 | grep -iE "hv|hypervisor|apple.*kernel" | head -40; true'
    fi
    finish kernel.txt
}

# ---------------------------------------------------------------- 5. clients
sec_clients() {
    begin clients.txt "Hypervisor.framework / Virtualization.framework clients: entitlements and hv_ imports"
    local p n=0
    local -a bins=()
    for p in /opt/homebrew/bin/vfkit /usr/local/bin/vfkit \
             /Applications/UTM.app/Contents/MacOS/UTM \
             /Applications/VirtualBox.app/Contents/MacOS/VBoxHeadless \
             /Applications/VirtualBox.app/Contents/MacOS/VirtualBoxVM \
             /usr/local/bin/qemu-system-x86_64 \
             "$HOME/Library/Android/sdk/emulator/qemu/darwin-x86_64/qemu-system-x86_64"; do
        [ -e "$p" ] && bins+=("$p")
    done
    if [ -d /Applications/Docker.app/Contents ]; then
        while IFS= read -r -d '' p; do
            [ "$n" -ge 20 ] && break
            file -b "$p" 2>/dev/null | grep -q 'Mach-O' || continue
            bins+=("$p")
            n=$((n + 1))
        done < <(find /Applications/Docker.app/Contents -type f \
                    \( -iname '*virtualization*' -o -iname '*vm*' \) -print0 2>/dev/null)
    fi

    if [ ${#bins[@]} -eq 0 ]; then
        echo "none of the listed clients are installed" >> "$CUR"
    fi
    for p in ${bins[@]+"${bins[@]}"}; do
        printf '\n##### %s\n' "$p" >> "$CUR"
        step "entitlements (XML)" sh -c 'codesign -d --entitlements - --xml "$1" 2>/dev/null' _ "$p"
        step "nm -u | grep _hv_" bash -c 'nm -u "$1" 2>&1 | grep "_hv_"; true' _ "$p"
    done
    finish clients.txt
}

# ---------------------------------------------------------- 7. last panic
sec_panic() {
    begin panic.txt "last kernel panic: the boot log and the newest panic report"
    step "kernel panic lines, this boot (last 50)" bash -c "log show --last boot --style compact --predicate 'process == \"kernel\" AND eventMessage CONTAINS[c] \"panic\"' 2>/dev/null | tail -n 50"
    local latest
    latest=$(ls -t /Library/Logs/DiagnosticReports/*.panic /Library/Logs/DiagnosticReports/Kernel*.ips 2>/dev/null | head -n 1)
    if [ -n "$latest" ]; then
        step "newest panic report, first 150 lines: $latest" bash -c 'head -n 150 "$1"' _ "$latest"
    else
        printf '\nno panic report in /Library/Logs/DiagnosticReports\n' >> "$CUR"
    fi
    finish panic.txt
}

# ------------------------------------------------------------------- 6. kext
sec_kext() {
    begin kext.txt "RyzenHV kext: rhv-info and its log"
    local rhv=""
    if [ -x "$SCRIPT_DIR/../../build/rhv-info" ]; then
        rhv="$SCRIPT_DIR/../../build/rhv-info"
    elif command -v rhv-info >/dev/null 2>&1; then
        rhv=$(command -v rhv-info)
    fi
    if [ -z "$rhv" ]; then
        skip kext.txt "rhv-info not found next to build/ or in PATH"
        return
    fi
    step "rhv-info" "$rhv"
    step "rhv-info log (last 300 lines)" bash -c '"$1" log 2>&1 | tail -n 300' _ "$rhv"
    finish kext.txt
}

main() {
    if [ "$ARCH" != x86_64 ]; then
        echo "WARNING: host is $ARCH, not x86_64. The lldb disassembly and the probe" >&2
        echo "         run need an x86_64 Mac and are skipped; other sections still run." >&2
    fi
    sec_system
    sec_hypervisor
    sec_virtualization
    sec_kernel
    sec_clients
    sec_kext
    sec_panic

    echo
    echo "Section summary:"
    printf '  %s\n' ${RESULTS[@]+"${RESULTS[@]}"}
    echo
    echo "Output directory: $OUT"
    if tar -czf "$TARBALL" -C "$HOME" "$(basename "$OUT")"; then
        echo "Tarball: $TARBALL"
    else
        echo "tar failed; the directory $OUT is still there" >&2
    fi
}

main "$@"
