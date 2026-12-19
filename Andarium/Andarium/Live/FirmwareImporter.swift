// SPDX-License-Identifier: GPL-2.0-or-later

import AndariumCore
import Foundation
import GuestHostCore

/// The live firmware import (`FirmwareImporting`): the Firmarium importer
/// (firmarium/importer, C interface `firmarium/importer.h`) unpacks the
/// firmware into a Guest Bundle, and its Path T assembler writes a release
/// directory from the bundle and the system Andarium carries. The release is
/// the guest folder's `firmarium-system` (`FirmwareSystem`), which the next
/// launch of this virtual machine boots in place of Andarium's own.
struct LiveFirmwareImporter: FirmwareImporting {
    /// The guest folder of this launch's virtual machine.
    let guestFolder: URL
    /// The release the imported system runs on (Andarium's `andarium-system`).
    let base: URL
    let harnessFirmware: URL?

    /// The space an import leaves free: a running guest pauses below 1 GiB.
    nonisolated static let reserveBytes: UInt64 = 1 << 30

    func importFirmware(_ file: URL, progress: @escaping @Sendable (String) -> Void) async throws
        -> FirmwareImportSummary
    {
        let job = ImportJob(progress: progress)
        return try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { continuation in
                DispatchQueue.global(qos: .userInitiated).async {
                    continuation.resume(with: Result { try run(file, job: job) })
                }
            }
        } onCancel: {
            job.cancel()
        }
    }

    /// The steps of the last import, and how it ended, beside its system.
    nonisolated static let logName = "firmarium-import.log"
    /// The bundle's manifest (`bundle.json`), kept in the imported system.
    nonisolated static let bundleRecordName = "firmarium-bundle.json"

    func records() -> [BugReportArchive.Entry] {
        let system = FirmwareSystem.folder(in: guestFolder)
        return [
            (guestFolder.appendingPathComponent(Self.logName), "firmarium/import.log"),
            (system.appendingPathComponent("firmarium-path-t.json"), "firmarium/path-t.json"),
            (system.appendingPathComponent(Self.bundleRecordName), "firmarium/bundle.json"),
        ].compactMap { file, name in
            BoundedFile.read(file, limit: 1 << 20).map { BugReportArchive.Entry(name: name, data: $0) }
        }
    }

    private nonisolated func run(_ file: URL, job: ImportJob) throws -> FirmwareImportSummary {
        do {
            let summary = try assemble(file, job: job)
            job.keep(Self.logName, in: guestFolder, ending: "imported \(summary.releaseID)")
            return summary
        } catch is CancellationError {
            job.keep(Self.logName, in: guestFolder, ending: "cancelled")
            throw CancellationError()
        } catch {
            job.keep(Self.logName, in: guestFolder, ending: "failed: \(error.localizedDescription)")
            throw error
        }
    }

    private nonisolated func assemble(_ file: URL, job: ImportJob) throws -> FirmwareImportSummary {
        let manager = FileManager.default
        try manager.createDirectory(at: guestFolder, withIntermediateDirectories: true)
        let scratch = guestFolder.appendingPathComponent(".firmarium-import", isDirectory: true)
        let staged = guestFolder.appendingPathComponent(".firmarium-system.new", isDirectory: true)
        try? manager.removeItem(at: scratch)
        try? manager.removeItem(at: staged)
        try manager.createDirectory(at: scratch, withIntermediateDirectories: true)
        defer {
            try? manager.removeItem(at: scratch)
            try? manager.removeItem(at: staged)
        }
        let bundle = scratch.appendingPathComponent("bundle", isDirectory: true)
        try job.call(cancelledWith: Int32(FIRMARIUM_IMPORT_CANCELLED)) { log, context, error, errorSize in
            firmarium_import(
                file.path, bundle.path, nil, Self.reserveBytes, log, context, nil, 0, error, errorSize)
        }
        // The bundle holds what the assembly reads: a copy Files made for this pick (`PickedFolder`) goes now,
        // which leaves its size free for the system disk. A file elsewhere (a harness's) is never touched.
        if Self.isPickedCopy(file) { try? manager.removeItem(at: file) }
        var release = [CChar](repeating: 0, count: 128)
        try job.call(cancelledWith: Int32(FIRMARIUM_IMPORT_CANCELLED)) { log, context, error, errorSize in
            firmarium_assemble_path_t(
                bundle.path, base.path, staged.path, 0, nil, Self.reserveBytes, log, context,
                &release, release.count, error, errorSize)
        }
        try? manager.copyItem(
            at: bundle.appendingPathComponent("bundle.json"), to: staged.appendingPathComponent(Self.bundleRecordName))
        let summary = try Self.summary(of: staged, releaseID: release.withUnsafeBufferPointer { String(cString: $0.baseAddress!) })
        let target = FirmwareSystem.folder(in: guestFolder)
        try? manager.removeItem(at: target)
        try manager.moveItem(at: staged, to: target)
        var values = URLResourceValues()
        values.isExcludedFromBackup = true
        var excluded = target
        try? excluded.setResourceValues(values)
        return summary
    }

    /// Whether `file` is a copy the picker made, in the folder of the picks.
    nonisolated static func isPickedCopy(_ file: URL) -> Bool {
        let picks = PickedFolder.directory.resolvingSymlinksInPath().path + "/"
        return PickedFolder.isInTemporaryDirectory(file) && file.resolvingSymlinksInPath().path.hasPrefix(picks)
    }

    /// "Android 17, Generic System": the release and the model the
    /// assembler's record (`firmarium-path-t.json`) names.
    nonisolated static func summary(of release: URL, releaseID: String) throws -> FirmwareImportSummary {
        let data = try Data(contentsOf: release.appendingPathComponent("firmarium-path-t.json"))
        let record = try JSONSerialization.jsonObject(with: data) as? [String: Any]
        let android = record?["android"] as? [String: Any]
        var words: [String] = []
        if let version = android?["release"] as? String, !version.isEmpty { words.append("Android \(version)") }
        if let model = android?["model"] as? String, !model.isEmpty { words.append(model) }
        return FirmwareImportSummary(releaseID: releaseID, system: words.isEmpty ? releaseID : words.joined(separator: ", "))
    }
}

/// The imported system of a guest folder.
nonisolated enum FirmwareSystem {
    static let folderName = "firmarium-system"

    static func folder(in guestFolder: URL) -> URL {
        guestFolder.appendingPathComponent(folderName, isDirectory: true)
    }

    /// The folder's imported release, when it has one to boot.
    static func release(in guestFolder: URL) -> URL? {
        let folder = folder(in: guestFolder)
        let manifest = folder.appendingPathComponent("release-manifest.json")
        return FileManager.default.fileExists(atPath: manifest.path) ? folder : nil
    }
}

/// Why an import failed, in the importer's words (English, as logs are).
nonisolated struct FirmwareImportFailure: LocalizedError {
    let code: Int32
    let message: String
    var errorDescription: String? { message }
}

/// One import's progress and cancellation, which the importer's C log
/// callback reads on the importer's thread.
private nonisolated final class ImportJob: @unchecked Sendable {
    private let lock = NSLock()
    private var cancelled = false
    private let progress: @Sendable (String) -> Void

    init(progress: @escaping @Sendable (String) -> Void) {
        self.progress = progress
    }

    func cancel() { lock.withLock { cancelled = true } }
    var isCancelled: Bool { lock.withLock { cancelled } }

    private var lines: [String] = []

    func tell(_ line: String) {
        lock.withLock {
            // The log keeps the last thousand steps.
            if lines.count >= 1000 { lines.removeFirst() }
            lines.append(line)
        }
        progress(line)
    }

    /// Writes the steps and how the import ended as `name` in `folder`.
    func keep(_ name: String, in folder: URL, ending: String) {
        let text = lock.withLock { lines + [ending] }.joined(separator: "\n") + "\n"
        try? Data(text.utf8).write(to: folder.appendingPathComponent(name), options: .atomic)
    }

    /// Runs one importer call with this job as its log context, and throws
    /// what it reports.
    func call(
        cancelledWith cancelledCode: Int32,
        _ body: (firmarium_import_log, UnsafeMutableRawPointer, UnsafeMutablePointer<CChar>, Int) -> Int32
    ) throws {
        if isCancelled { throw CancellationError() }
        var error = [CChar](repeating: 0, count: 2048)
        let context = Unmanaged.passUnretained(self).toOpaque()
        let log: firmarium_import_log = { context, line in
            guard let context else { return 0 }
            let job = Unmanaged<ImportJob>.fromOpaque(context).takeUnretainedValue()
            if let line { job.tell(String(cString: line)) }
            return job.isCancelled ? 1 : 0
        }
        let code = withExtendedLifetime(self) {
            error.withUnsafeMutableBufferPointer { buffer in
                body(log, context, buffer.baseAddress!, buffer.count)
            }
        }
        if code == cancelledCode || isCancelled { throw CancellationError() }
        guard code == 0 else {
            throw FirmwareImportFailure(code: code, message: error.withUnsafeBufferPointer { String(cString: $0.baseAddress!) })
        }
    }
}
