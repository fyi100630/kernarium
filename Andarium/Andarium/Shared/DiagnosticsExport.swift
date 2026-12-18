// SPDX-License-Identifier: GPL-2.0-or-later

import AndariumCore
import Foundation

/// Share diagnostics (Firmarium): what the host knows of this virtual
/// machine's starts, in a zip the share sheet saves to Files, for a start
/// that ended before Android could make its own bug report. It holds the
/// bug report's host records with the application's container paths taken
/// out (`BugReportAttachments`: the session records with the boot's console
/// output, the start records, the stalls and MetricKit's reports), the
/// failure screen's report, the capabilities this installation was signed
/// with, and the records of an imported system (`FirmwareImporting.records`).
nonisolated enum DiagnosticsWords {
    static var share: String {
        String(localized: "Share diagnostics", comment: "A button on the screen shown when the virtual machine stopped: it shares a file with the records of its starts, for whoever looks into the problem.")
    }
    static var title: String {
        String(localized: "Collecting diagnostics", comment: "The title of the card shown while the diagnostics file is made.")
    }
    static var collecting: String {
        String(localized: "Reading the records of the virtual machine\u{2019}s starts\u{2026}", comment: "The step shown while the diagnostics file is made.")
    }
    static var failed: String {
        String(localized: "The diagnostics could not be collected", comment: "The title of the alert when the diagnostics file could not be made; the reason follows.")
    }
}

/// The zip of the diagnostics, written in the temporary folder.
nonisolated enum DiagnosticsArchive {
    static let reportName = "firmarium/report.txt"

    static func write(_ entries: [BugReportArchive.Entry], date: Date = .now) throws -> URL {
        let manager = FileManager.default
        let folder = manager.temporaryDirectory.appendingPathComponent("Diagnostics", isDirectory: true)
        try manager.createDirectory(at: folder, withIntermediateDirectories: true)
        let formatter = DateFormatter()
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "yyyyMMdd-HHmmss"
        let file = folder.appendingPathComponent("andarium-diagnostics-\(formatter.string(from: date)).zip")
        try? manager.removeItem(at: file)
        // An archive with no entry: its end record alone, which the entries
        // are appended to (`BugReportArchive`).
        var empty = Data([0x50, 0x4b, 0x05, 0x06])
        empty.append(Data(count: 18))
        try empty.write(to: file)
        do {
            try BugReportArchive.append(entries, to: file, date: date)
        } catch {
            try? manager.removeItem(at: file)
            throw error
        }
        return file
    }
}

extension AppModel {
    /// Makes the diagnostics behind the busy overlay and opens the share
    /// sheet on them; the file is deleted on every outcome of the sheet.
    func shareDiagnostics() {
        let own = [
            BugReportArchive.Entry(name: DiagnosticsArchive.reportName, data: Data((runReport + "\n").utf8)),
            EntitlementReport.entry(host.memoryEntitlements),
        ] + (firmwareImporter?.records() ?? [])
        runOperation(
            BusyState(title: DiagnosticsWords.title, detail: DiagnosticsWords.collecting),
            failure: DiagnosticsWords.failed
        ) { [diagnosticsDirectory, metricKitDirectory, diagnosticsContainers] _ in
            try await Task.detached(priority: .userInitiated) {
                let records = diagnosticsDirectory.map {
                    BugReportAttachments.entries(
                        from: $0, containers: diagnosticsContainers, metricKit: metricKitDirectory)
                } ?? []
                return try DiagnosticsArchive.write(own + records)
            }.value
        } finished: { [weak self] file in
            self?.shareDiagnosticsFile(file)
        }
    }
}
