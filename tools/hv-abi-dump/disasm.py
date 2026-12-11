"""lldb helpers for hv-abi-dump.sh. Load inside lldb with:

    command script import /path/to/disasm.py

Commands (need a live process: the framework images come from the dyld
shared cache, so they only exist once the process has loaded them):

    hvdump-disasm <disasm-out> <symtab-out>
        Module 'Hypervisor': writes the Intel-syntax disassembly of every code
        symbol (exported and private, sorted by address, with name, address and
        size) to <disasm-out>, and the whole symbol table to <symtab-out>.

    hvdump-syms <out>
        Module 'Virtualization': writes every symbol whose name matches
        'hv_' or 'Hypervisor' to <out>.

Read-only: nothing is written except the files named on the command line.
"""

import re
import shlex

import lldb

CODE_TYPES = frozenset(
    getattr(lldb, n)
    for n in ("eSymbolTypeCode", "eSymbolTypeResolver", "eSymbolTypeTrampoline")
    if hasattr(lldb, n)
)

SYMBOL_TYPE_NAMES = {}
for _name in dir(lldb):
    if _name.startswith("eSymbolType") and isinstance(getattr(lldb, _name), int):
        SYMBOL_TYPE_NAMES.setdefault(getattr(lldb, _name), _name)

HV_NAME = re.compile(r"hv_|Hypervisor")


def _module(target, filename):
    for i in range(target.GetNumModules()):
        mod = target.GetModuleAtIndex(i)
        if mod.GetFileSpec().GetFilename() == filename:
            return mod
    return None


def _file_addr(sym):
    return sym.GetStartAddress().GetFileAddress()


def _size(sym):
    end = sym.GetEndAddress()
    if not end.IsValid():
        return 0
    return max(0, end.GetFileAddress() - _file_addr(sym))


def _symbols(mod):
    syms = [mod.GetSymbolAtIndex(i) for i in range(mod.GetNumSymbols())]
    syms = [s for s in syms if s.GetStartAddress().IsValid()]
    syms.sort(key=lambda s: (_file_addr(s), s.GetName() or ""))
    return syms


def _disasm_lines(target, sym):
    insts = sym.GetInstructions(target, "intel")
    return ["    " + str(insts.GetInstructionAtIndex(i)).rstrip()
            for i in range(insts.GetSize())]


def _parse_args(command, count, usage, result):
    args = shlex.split(command)
    if len(args) != count:
        result.SetError("usage: " + usage)
        return None
    return args


def _live_target(debugger):
    target = debugger.GetSelectedTarget()
    if target is None or not target.IsValid():
        return None
    return target


def hvdump_disasm(debugger, command, result, _internal_dict):
    args = _parse_args(command, 2, "hvdump-disasm <disasm-out> <symtab-out>", result)
    if args is None:
        return
    target = _live_target(debugger)
    mod = _module(target, "Hypervisor") if target else None
    if mod is None:
        result.SetError("module 'Hypervisor' is not loaded (is the process running?)")
        return

    syms = _symbols(mod)
    code = [s for s in syms if s.GetType() in CODE_TYPES]

    with open(args[0], "w") as f:
        f.write("# Hypervisor: %d code symbols (exported and private), Intel syntax\n" % len(code))
        for s in code:
            name = s.GetName() or "?"
            f.write("\n%s  addr=0x%016x size=%d\n" % (name, _file_addr(s), _size(s)))
            try:
                f.write("\n".join(_disasm_lines(target, s)) + "\n")
            except Exception as exc:  # keep going; one bad symbol should not stop the dump
                f.write("    [disassembly failed: %s]\n" % exc)

    with open(args[1], "w") as f:
        f.write("# Hypervisor: %d symbols of all types, sorted by address\n" % len(syms))
        f.write("# address          size  type                   name\n")
        for s in syms:
            kind = SYMBOL_TYPE_NAMES.get(s.GetType(), str(s.GetType()))
            f.write("0x%016x %6d  %-22s %s\n"
                    % (_file_addr(s), _size(s), kind, s.GetName() or "?"))

    result.AppendMessage("hvdump-disasm: %d code symbols -> %s, %d symbols -> %s"
                         % (len(code), args[0], len(syms), args[1]))


def hvdump_syms(debugger, command, result, _internal_dict):
    args = _parse_args(command, 1, "hvdump-syms <out>", result)
    if args is None:
        return
    target = _live_target(debugger)
    mod = _module(target, "Virtualization") if target else None
    if mod is None:
        result.SetError("module 'Virtualization' is not loaded (is the process running?)")
        return

    syms = [s for s in _symbols(mod) if HV_NAME.search(s.GetName() or "")]
    with open(args[0], "w") as f:
        f.write("# Virtualization: %d symbols matching hv_ or Hypervisor\n" % len(syms))
        f.write("# address          size  type                   name\n")
        for s in syms:
            kind = SYMBOL_TYPE_NAMES.get(s.GetType(), str(s.GetType()))
            f.write("0x%016x %6d  %-22s %s\n"
                    % (_file_addr(s), _size(s), kind, s.GetName() or "?"))

    result.AppendMessage("hvdump-syms: %d matching symbols -> %s" % (len(syms), args[0]))


def __lldb_init_module(debugger, _internal_dict):
    debugger.HandleCommand(
        "command script add -f %s.hvdump_disasm hvdump-disasm" % __name__)
    debugger.HandleCommand(
        "command script add -f %s.hvdump_syms hvdump-syms" % __name__)
