// SPDX-License-Identifier: GPL-2.0-or-later

import AndariumCore
import SwiftUI
import UniformTypeIdentifiers

/// Importing an Android firmware file as the system of the virtual machine
/// this launch runs (Firmarium, docs/firmarium/architecture.md): the
/// firmware's system on Andarium's vendor (Path T), as an unsigned proof that
/// starts only a new virtual machine. The live application supplies the
/// importer; the preview has none, and offers no import.
protocol FirmwareImporting: Sendable {
    /// The file a harness launch names in place of the Files picker
    /// (`FIRMARIUM_IMPORT_FIRMWARE`).
    var harnessFirmware: URL? { get }
    /// Imports `file`, telling each step as it starts; throws
    /// `CancellationError` once cancelled, leaving nothing behind.
    func importFirmware(_ file: URL, progress: @escaping @Sendable (String) -> Void) async throws
        -> FirmwareImportSummary
    /// What the diagnostics carry of the imports (`DiagnosticsExport`): the
    /// last import's steps and the imported system's records.
    func records() -> [BugReportArchive.Entry]
}

/// What an import made: the system's identity, in the words of its build.
nonisolated struct FirmwareImportSummary: Sendable, Equatable {
    var releaseID: String
    /// "Android 17, Generic System" and the like; technical, so not translated.
    var system: String
}

/// The words of the import.
nonisolated enum FirmwareImportWords {
    static var button: String {
        String(localized: "Import Android firmware", comment: "A button on the screen of a virtual machine that has not been set up: it makes the system of an Android firmware file the person picks this virtual machine's system.")
    }
    static var title: String {
        String(localized: "Importing firmware", comment: "The title of the card shown while a firmware file is imported.")
    }
    static var reading: String {
        String(localized: "Reading the firmware file\u{2026}", comment: "The first step of a firmware import.")
    }
    static var failed: String {
        String(localized: "The firmware could not be imported", comment: "The title of the card when a firmware import failed; the reason follows, in English.")
    }
    static var imported: String {
        String(localized: "Firmware imported", comment: "The title of the card when a firmware import finished.")
    }
    static var reopen: String {
        String(localized: "Close and reopen Andarium, then set up the virtual machine to start the imported system.", comment: "After a firmware import: what the person does next. The imported system's name is shown above it.")
    }
}

extension AppModel {
    /// Imports `file` behind the busy overlay. The card stays when the import
    /// ends and says how; the system is read at the next launch.
    func importFirmware(_ file: URL, keeping picked: PickedFolder? = nil) {
        guard let importer = firmwareImporter else { return }
        runOperation(
            BusyState(title: FirmwareImportWords.title, detail: FirmwareImportWords.reading),
            failure: FirmwareImportWords.failed,
            ending: { (summary: FirmwareImportSummary) in
                BusyWords(
                    title: FirmwareImportWords.imported,
                    detail: summary.system + "\n\n" + FirmwareImportWords.reopen)
            }
        ) { update in
            // The pick's folder is kept until the import has read the copy.
            defer { withExtendedLifetime(picked) {} }
            return try await importer.importFirmware(file) { line in update(BusyUpdate(detail: line)) }
        }
    }
}

/// The Welcome screen's way to import a firmware file: Files' copy-mode
/// picker, or the file a harness launch names.
struct FirmwareImportButton: View {
    @Environment(AppModel.self) private var model
    @State private var picking = false

    var body: some View {
        if let importer = model.firmwareImporter {
            Button {
                if let file = importer.harnessFirmware {
                    model.importFirmware(file)
                } else {
                    picking = true
                }
            } label: {
                Text(FirmwareImportWords.button)
                    .font(.body.weight(.semibold))
                    .frame(width: 220, height: 50)
            }
            .buttonStyle(.glass)
            .disabled(!model.host.runsGuestGraphics || model.busy != nil)
            .documentCopyPicker(isPresented: $picking, types: [.item]) { result in
                switch result {
                case let .success(picked):
                    if let file = picked.urls.first { model.importFirmware(file, keeping: picked.folder) }
                case let .failure(error):
                    model.alert = AppAlert(title: FirmwareImportWords.failed, message: error.localizedDescription)
                }
            }
        }
    }
}
