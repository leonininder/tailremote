import Foundation
import XCTest
@testable import TailRemote

final class ViewerURLTests: XCTestCase {
    func testViewerURLAsksForFullChroma() throws {
        let peer = try XCTUnwrap(URL(string: "https://host.example.ts.net:7443"))
        XCTAssertEqual(AppDelegate.fullChromaViewerURL(for: peer).absoluteString,
                       "https://host.example.ts.net:7443/?chroma=444")
    }

    func testViewerURLKeepsPathAndOtherOptions() throws {
        let url = try XCTUnwrap(URL(string: "https://host.example.ts.net:7443/display/1?codec=h264&chroma=420"))
        XCTAssertEqual(AppDelegate.fullChromaViewerURL(for: url).absoluteString,
                       "https://host.example.ts.net:7443/display/1?codec=h264&chroma=444")
    }
}
