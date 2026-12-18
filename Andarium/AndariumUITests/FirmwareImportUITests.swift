// SPDX-License-Identifier: GPL-2.0-or-later

import XCTest

/// A firmware file imported in the application boots (Firmarium).
///
/// The launch gives the application a guest instance of its own
/// (`ANDARIUM_GUEST_INSTANCE`) and names the firmware file in place of the
/// Files picker (`FIRMARIUM_IMPORT_FIRMWARE`, from the test runner's
/// `TEST_RUNNER_FIRMARIUM_IMPORT_FIRMWARE`; the test is skipped without it).
/// The Welcome screen's Import Android firmware imports it as the instance's
/// system; the next launch of the instance carries that system, and its first
/// start, set up as any other, boots it to the end of Android's first boot on
/// the Simulator's software renderer.
@MainActor
final class FirmwareImportUITests: XCTestCase {
    private func labelled(_ text: String, in app: XCUIApplication) -> XCUIElement {
        app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", text)).firstMatch
    }

    func testAnImportedFirmwareBootsToTheEndOfItsFirstStart() throws {
        continueAfterFailure = false
        guard let firmware = ProcessInfo.processInfo.environment["FIRMARIUM_IMPORT_FIRMWARE"], !firmware.isEmpty
        else { throw XCTSkip("no firmware: set TEST_RUNNER_FIRMARIUM_IMPORT_FIRMWARE") }
        let instance = "firmarium-import-\(UUID().uuidString.prefix(8))"
        let app = XCUIApplication()
        app.launchEnvironment["ANDARIUM_GUEST_INSTANCE"] = instance
        app.launchEnvironment["FIRMARIUM_IMPORT_FIRMWARE"] = firmware
        app.launchEnvironment["KERNARIUM_AUDIO_OUTPUT"] = "null"
        app.launch()

        let importButton = app.buttons["Import Android firmware"]
        XCTAssertTrue(importButton.waitForExistence(timeout: 120), "the Welcome screen has no import")
        importButton.tap()
        let imported = labelled("Firmware imported", in: app)
        let failed = labelled("The firmware could not be imported", in: app)
        let deadline = Date().addingTimeInterval(1200)
        while !imported.exists, !failed.exists, Date() < deadline { _ = imported.waitForExistence(timeout: 5) }
        XCTAssertFalse(failed.exists, "the import failed: \(app.staticTexts.allElementsBoundByIndex.map(\.label))")
        XCTAssertTrue(imported.exists, "the import did not end")
        XCTAssertTrue(labelled("Close and reopen Andarium", in: app).exists, "the card does not say what comes next")

        // The next launch of the instance carries the imported system.
        app.terminate()
        app.launch()
        let setUp = app.buttons["Set up virtual machine"]
        XCTAssertTrue(setUp.waitForExistence(timeout: 120), "there is no Welcome screen")
        setUp.tap()
        let create = app.buttons["Create"]
        XCTAssertTrue(create.waitForExistence(timeout: 30), "the create sheet did not open")
        create.tap()
        let start = app.buttons["Start and set up"]
        XCTAssertTrue(start.waitForExistence(timeout: 600), "the virtual machine was not created")
        start.tap()

        // The first start's boot screen, then the session once Android's first boot ends.
        let first = labelled("First start", in: app)
        XCTAssertTrue(first.waitForExistence(timeout: 120), "the first start did not begin")
        XCTAssertTrue(first.waitForNonExistence(timeout: 1500), "the boot did not end")
        XCTAssertFalse(labelled("could not start", in: app).exists, "the start failed")
    }
}
