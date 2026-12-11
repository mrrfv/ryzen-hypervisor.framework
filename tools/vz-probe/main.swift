// vz-probe: boots a Linux guest through Apple's Virtualization.framework and
// reports every error VZ returns. Tool messages go to stderr ("vz-probe: ..."),
// the guest console goes to stdout.
//
// Exit codes:
//   0  guest booted and stopped cleanly, or ran for --seconds
//   1  VZ not supported on this machine
//   2  configuration rejected (validate() or disk attachment failed)
//   3  start failed
//   4  error while running
//   64 bad arguments or missing input file (VZ not reached)

import Foundation
import Virtualization
import Darwin

// MARK: - Helpers

func say(_ message: String) {
    FileHandle.standardError.write(Data("vz-probe: \(message)\n".utf8))
}

func describe(_ error: Error) -> String {
    let ns = error as NSError
    return "domain=\(ns.domain) code=\(ns.code) localizedDescription=\(ns.localizedDescription) userInfo=\(ns.userInfo)"
}

let usage = """
usage: vz-probe --kernel <path> [options]
  --kernel <path>     Linux kernel image (required)
  --initrd <path>     initial ramdisk (optional)
  --cmdline <string>  kernel command line (default "console=hvc0")
  --cpus N            virtual CPUs (default 2)
  --memory MiB        memory in MiB (default 1024)
  --seconds N         stop after N seconds (default 0 = until guest stops or Ctrl-C)
  --disk <path>       raw disk image, attached read-only as virtio block (optional)
exit codes: 0 guest stopped cleanly or --seconds elapsed, 1 VZ not supported,
            2 configuration rejected, 3 start failed, 4 error while running,
            64 bad arguments or missing file
"""

func sysctlInt(_ name: String) -> String {
    var value: Int32 = 0
    var size = MemoryLayout<Int32>.size
    guard sysctlbyname(name, &value, &size, nil, 0) == 0 else {
        return "unavailable (errno \(errno))"
    }
    return String(value)
}

func sysctlString(_ name: String) -> String {
    var size = 0
    guard sysctlbyname(name, nil, &size, nil, 0) == 0, size > 0 else {
        return "unavailable (errno \(errno))"
    }
    var buffer = [CChar](repeating: 0, count: size)
    guard sysctlbyname(name, &buffer, &size, nil, 0) == 0 else {
        return "unavailable (errno \(errno))"
    }
    return String(cString: buffer)
}

// Terminal state: stdin is put in raw mode while the VM runs. ISIG is kept on
// so Ctrl-C reaches this tool (it stops the VM) instead of the guest.
var savedTermios = termios()
var rawApplied = false

func finish(_ code: Int32) -> Never {
    if rawApplied {
        tcsetattr(STDIN_FILENO, TCSANOW, &savedTermios)
        rawApplied = false
    }
    say("exit \(code)")
    exit(code)
}

final class Delegate: NSObject, VZVirtualMachineDelegate {
    func guestDidStop(_ virtualMachine: VZVirtualMachine) {
        say("guest stopped (guestDidStop)")
        finish(0)
    }

    func virtualMachine(_ virtualMachine: VZVirtualMachine, didStopWithError error: Error) {
        say("VM stopped with error (didStopWithError): \(describe(error))")
        finish(4)
    }
}

// MARK: - Arguments

struct Options {
    var kernel: String?
    var initrd: String?
    var cmdline = "console=hvc0"
    var cpus = 2
    var memoryMiB: UInt64 = 1024
    var seconds = 0
    var disk: String?
}

func fail(_ message: String) -> Never {
    say(message)
    FileHandle.standardError.write(Data((usage + "\n").utf8))
    exit(64)
}

var opts = Options()
let args = Array(CommandLine.arguments.dropFirst())
var argIndex = 0

func takeValue(_ name: String) -> String {
    guard argIndex + 1 < args.count else { fail("missing value for \(name)") }
    argIndex += 1
    return args[argIndex]
}

if args.isEmpty {
    FileHandle.standardError.write(Data((usage + "\n").utf8))
    exit(64)
}

while argIndex < args.count {
    switch args[argIndex] {
    case "--kernel": opts.kernel = takeValue("--kernel")
    case "--initrd": opts.initrd = takeValue("--initrd")
    case "--cmdline": opts.cmdline = takeValue("--cmdline")
    case "--cpus":
        guard let n = Int(takeValue("--cpus")), n > 0 else { fail("--cpus needs a positive integer") }
        opts.cpus = n
    case "--memory":
        guard let n = UInt64(takeValue("--memory")), n > 0 else { fail("--memory needs a positive MiB value") }
        opts.memoryMiB = n
    case "--seconds":
        guard let n = Int(takeValue("--seconds")), n >= 0 else { fail("--seconds needs an integer >= 0") }
        opts.seconds = n
    case "--disk": opts.disk = takeValue("--disk")
    case "-h", "--help":
        print(usage)
        exit(0)
    default:
        fail("unknown argument \(args[argIndex])")
    }
    argIndex += 1
}

guard let kernelPath = opts.kernel else { fail("--kernel is required") }

func requireFile(_ path: String, _ what: String) {
    var isDir: ObjCBool = false
    if !FileManager.default.fileExists(atPath: path, isDirectory: &isDir) || isDir.boolValue {
        say("\(what) not found or not a regular file: \(path)")
        exit(64)
    }
}
requireFile(kernelPath, "kernel")
if let p = opts.initrd { requireFile(p, "initrd") }
if let p = opts.disk { requireFile(p, "disk") }

// MARK: - Host report

say("macOS \(ProcessInfo.processInfo.operatingSystemVersionString)")
say("VZVirtualMachine.isSupported = \(VZVirtualMachine.isSupported)")
say("kern.hv_support = \(sysctlInt("kern.hv_support"))")
say("machdep.cpu.brand_string = \(sysctlString("machdep.cpu.brand_string"))")

if !VZVirtualMachine.isSupported {
    say("Virtualization.framework reports not supported on this machine")
    finish(1)
}

// MARK: - Configuration

let bootLoader = VZLinuxBootLoader(kernelURL: URL(fileURLWithPath: kernelPath))
bootLoader.commandLine = opts.cmdline
if let p = opts.initrd {
    bootLoader.initialRamdiskURL = URL(fileURLWithPath: p)
}

let config = VZVirtualMachineConfiguration()
config.bootLoader = bootLoader
config.cpuCount = opts.cpus
config.memorySize = opts.memoryMiB * 1024 * 1024

let serial = VZVirtioConsoleDeviceSerialPortConfiguration()
serial.attachment = VZFileHandleSerialPortAttachment(
    fileHandleForReading: FileHandle.standardInput,
    fileHandleForWriting: FileHandle.standardOutput)
config.serialPorts = [serial]
config.entropyDevices = [VZVirtioEntropyDeviceConfiguration()]

if let p = opts.disk {
    do {
        let attachment = try VZDiskImageStorageDeviceAttachment(
            url: URL(fileURLWithPath: p), readOnly: true)
        config.storageDevices = [VZVirtioBlockDeviceConfiguration(attachment: attachment)]
    } catch {
        say("cannot attach disk \(p): \(describe(error))")
        finish(2)
    }
}

do {
    try config.validate()
} catch {
    say("validate() failed: \(describe(error))")
    finish(2)
}
say("configuration valid: cpus=\(opts.cpus) memory=\(opts.memoryMiB)MiB kernel=\(kernelPath) cmdline=\"\(opts.cmdline)\"")

// MARK: - VM

let vm = VZVirtualMachine(configuration: config, queue: .main)
let delegate = Delegate()
vm.delegate = delegate

func forceStop(exitCode: Int32) {
    guard vm.canStop else { finish(exitCode) }
    vm.stop { error in
        if let error = error {
            say("stop failed: \(describe(error))")
            finish(4)
        }
        finish(exitCode)
    }
}

var stateObserver: NSKeyValueObservation?
stateObserver = vm.observe(\.state, options: [.initial, .new]) { obj, _ in
    say("state: \(obj.state)")
    if obj.state == .error {
        // Give the delegate a moment to report the NSError before exiting.
        DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(500)) {
            say("VM is in the error state")
            finish(4)
        }
    }
}

// Ctrl-C (SIGINT, since ISIG is kept) stops the VM and exits.
signal(SIGINT, SIG_IGN)
let interruptSource = DispatchSource.makeSignalSource(signal: SIGINT, queue: .main)
interruptSource.setEventHandler {
    say("SIGINT: stopping VM")
    forceStop(exitCode: 0)
}
interruptSource.resume()

if opts.seconds > 0 {
    DispatchQueue.main.asyncAfter(deadline: .now() + .seconds(opts.seconds)) {
        say("--seconds \(opts.seconds) elapsed: stopping VM")
        forceStop(exitCode: 0)
    }
}

if isatty(STDIN_FILENO) != 0, tcgetattr(STDIN_FILENO, &savedTermios) == 0 {
    var raw = savedTermios
    cfmakeraw(&raw)
    raw.c_lflag |= tcflag_t(ISIG)
    if tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0 {
        rawApplied = true
    }
}

// The current SDK imports start(completionHandler:) with a Result argument
// (available since macOS 11), so the error is taken from .failure.
say("starting VM")
vm.start { result in
    switch result {
    case .failure(let error):
        say("start failed: \(describe(error))")
        finish(3)
    case .success:
        say("start accepted, guest booting (console on stdout)")
    }
}

dispatchMain()
