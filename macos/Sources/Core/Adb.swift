import Foundation

private final class PipeCollector {
    private let lock = NSLock()
    private var data = Data()

    func append(_ chunk: Data) {
        lock.lock()
        data.append(chunk)
        lock.unlock()
    }

    var text: String {
        lock.lock()
        defer { lock.unlock() }
        return String(data: data, encoding: .utf8) ?? ""
    }
}

final class Adb {
    private static let binaryLock = NSLock()
    private static var cachedBinary: String?
    private static var binaryChecked = false
    private static let ioQueue = DispatchQueue(label: "gprocontrol.adb.io", qos: .userInitiated)

    static func binary(forceRefresh: Bool = false) -> String? {
        binaryLock.lock()
        if !forceRefresh {
            if let cached = cachedBinary, FileManager.default.isExecutableFile(atPath: cached) {
                binaryLock.unlock()
                return cached
            }
            if binaryChecked && cachedBinary == nil {
                binaryLock.unlock()
                return nil
            }
        }
        binaryLock.unlock()

        var candidates: [String] = []
        if let bundled = Bundle.main.resourceURL?.appendingPathComponent("adb").path {
            candidates.append(bundled)
        }
        candidates.append(contentsOf: [
            "/opt/homebrew/bin/adb",
            "/usr/local/bin/adb",
            NSHomeDirectory() + "/Library/Android/sdk/platform-tools/adb",
        ])
        var resolved: String?
        for path in candidates where FileManager.default.isExecutableFile(atPath: path) {
            resolved = path
            break
        }
        if resolved == nil {
            let which = run("/bin/zsh", ["-lc", "command -v adb"])
            if which.code == 0, !which.out.isEmpty, FileManager.default.isExecutableFile(atPath: which.out) {
                resolved = which.out
            }
        }

        binaryLock.lock()
        cachedBinary = resolved
        binaryChecked = true
        binaryLock.unlock()
        return resolved
    }

    static func usesBundledBinary() -> Bool {
        guard let bin = binary(),
              let bundled = Bundle.main.resourceURL?.appendingPathComponent("adb").path else { return false }
        return bin == bundled
    }

    private static func run(_ path: String, _ args: [String], timeout: TimeInterval = 5) -> (code: Int32, out: String) {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: path)
        process.arguments = args
        let stdoutPipe = Pipe()
        let stderrPipe = Pipe()
        process.standardOutput = stdoutPipe
        process.standardError = stderrPipe

        let out = PipeCollector()
        let err = PipeCollector()
        let outReader = stdoutPipe.fileHandleForReading
        let errReader = stderrPipe.fileHandleForReading

        defer {
            outReader.readabilityHandler = nil
            errReader.readabilityHandler = nil
            try? outReader.close()
            try? errReader.close()
        }

        outReader.readabilityHandler = { h in
            let chunk = h.availableData
            if chunk.isEmpty { h.readabilityHandler = nil }
            else { out.append(chunk) }
        }
        errReader.readabilityHandler = { h in
            let chunk = h.availableData
            if chunk.isEmpty { h.readabilityHandler = nil }
            else { err.append(chunk) }
        }

        let done = DispatchSemaphore(value: 0)
        process.terminationHandler = { _ in done.signal() }

        do {
            try process.run()
        } catch {
            process.terminationHandler = nil
            return (-1, "")
        }

        let waitResult = done.wait(timeout: .now() + timeout)
        if waitResult == .timedOut {
            process.terminate()
            if done.wait(timeout: .now() + 0.25) == .timedOut, process.isRunning {
                kill(process.processIdentifier, SIGKILL)
                _ = done.wait(timeout: .now() + 0.25)
            }
            return (-1, "")
        }
        // Drain any remaining buffered bytes after process exit
        outReader.readabilityHandler = nil
        errReader.readabilityHandler = nil
        if let rem = try? outReader.readToEnd(), !rem.isEmpty {
            out.append(rem)
        }
        let text = out.text.trimmingCharacters(in: .whitespacesAndNewlines)
        return (process.terminationStatus, text)
    }

    // Explicit-address helpers (work regardless of Config.connectionMode, used by one-click APK installer)
    static func execOn(_ address: String, _ args: [String], timeout: TimeInterval = 5) -> (code: Int32, out: String)? {
        guard let bin = binary(), !address.isEmpty else { return nil }
        var result: (code: Int32, out: String)?
        ioQueue.sync { result = run(bin, ["-s", address] + args, timeout: timeout) }
        return result
    }

    static func connectTo(_ address: String) -> Bool {
        guard let bin = binary(), !address.isEmpty else { return false }
        var ok = false
        ioQueue.sync {
            _ = run(bin, ["connect", address], timeout: 5)
            ok = run(bin, ["-s", address, "get-state"], timeout: 4).out == "device"
        }
        return ok
    }

    static func shellOn(_ address: String, _ command: String, timeout: TimeInterval = 5) -> String? {
        guard let res = execOn(address, ["shell", command], timeout: timeout), res.code == 0 else { return nil }
        return res.out
    }

    static func pushTo(_ address: String, _ localPath: String, _ remotePath: String) -> Bool {
        guard let res = execOn(address, ["push", localPath, remotePath], timeout: 15) else { return false }
        return res.code == 0
    }

    static func installApkOn(_ address: String, _ localApkPath: String) -> Bool {
        guard let res = execOn(address, ["install", "-r", "-d", localApkPath], timeout: 30) else { return false }
        return res.code == 0
    }

    static func buildTvServiceCommand(_ commands: [[String]]) -> String {
        let joined = commands.map { parts in
            parts.map { "\\${IFS}\($0)" }.joined()
        }.joined(separator: ";")
        return "service call TvService 3 s16 \"sh -c eval\(joined)\""
    }

    @discardableResult
    static func tvServiceRunChainedOn(_ address: String, _ commands: [[String]], timeout: TimeInterval = 5) -> String? {
        shellOn(address, buildTvServiceCommand(commands), timeout: timeout)
    }

    // Configured-address helpers (for pure ADB mode)
    static func connect() -> Bool {
        guard Config.connectionMode == .adb, let addr = Config.adbAddress else { return false }
        return connectTo(addr)
    }

    static func shell(_ command: String, timeout: TimeInterval = 5) -> String? {
        guard Config.connectionMode == .adb, let addr = Config.adbAddress else { return nil }
        return shellOn(addr, command, timeout: timeout)
    }

    static func push(_ localPath: String, _ remotePath: String) -> Bool {
        guard Config.connectionMode == .adb, let addr = Config.adbAddress else { return false }
        return pushTo(addr, localPath, remotePath)
    }

    @discardableResult
    static func tvServiceRun(_ parts: [String]) -> String? {
        guard Config.connectionMode == .adb, let addr = Config.adbAddress else { return nil }
        return tvServiceRunChainedOn(addr, [parts])
    }
}
