import CoreMedia
import ScreenCaptureKit
import VideoToolbox
import XCTest
@testable import TailRemote

final class Chroma444Tests: XCTestCase {
    func testColorRoundTripsThroughCaptureConfiguration() {
        for color in [MediaColor.standard, .displayP3, MediaColor(gamut: .standard, chroma444: true),
                      MediaColor(gamut: .displayP3, chroma444: true)] {
            let config = SCStreamConfiguration()
            color.apply(to: config)
            XCTAssertEqual(MediaColor(configuration: config), color)
        }
        XCTAssertEqual(MediaColor(gamut: .hdr10, chroma444: true), .hdr10)
        XCTAssertEqual(MediaColor.standard.pixelFormat, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
    }

    func testProfileMapping() {
        XCTAssertEqual(TailRTCSession.resolveH264ProfileAndLimits("f40034").0, TailRTCSession.high444Profile)
        XCTAssertEqual(TailRTCSession.resolveH264ProfileAndLimits("640034").0, kVTProfileLevel_H264_High_5_2)
    }

    /// The low-latency encoder accepts the 4:4:4 profile and still emits 4:2:0; only the SPS tells the truth.
    func testOnlyOrdinaryRateControlEmits444() throws {
        try XCTSkipUnless(TailRTCSession.supportsChroma444, "No hardware 4:4:4 encoder")
        XCTAssertTrue(try encodedSPSIs444(lowLatency: false))
        XCTAssertFalse(try encodedSPSIs444(lowLatency: true))
    }

    private func encodedSPSIs444(lowLatency: Bool) throws -> Bool {
        var session: VTCompressionSession?
        let spec: [CFString: Any] = [
            kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder: true,
            kVTVideoEncoderSpecification_EnableLowLatencyRateControl: lowLatency
        ]
        XCTAssertEqual(VTCompressionSessionCreate(
            allocator: nil, width: 640, height: 480, codecType: kCMVideoCodecType_H264,
            encoderSpecification: spec as CFDictionary, imageBufferAttributes: nil, compressedDataAllocator: nil,
            outputCallback: nil, refcon: nil, compressionSessionOut: &session), noErr)
        let encoder = try XCTUnwrap(session)
        defer { VTCompressionSessionInvalidate(encoder) }
        VTSessionSetProperty(encoder, key: kVTCompressionPropertyKey_ProfileLevel, value: TailRTCSession.high444Profile)
        var buffer: CVPixelBuffer?
        CVPixelBufferCreate(nil, 640, 480, kCVPixelFormatType_32BGRA,
                            [kCVPixelBufferIOSurfacePropertiesKey: [:]] as CFDictionary, &buffer)
        let done = expectation(description: "encoded")
        nonisolated(unsafe) var is444 = false
        VTCompressionSessionEncodeFrame(encoder, imageBuffer: try XCTUnwrap(buffer), presentationTimeStamp: .zero,
                                        duration: .invalid, frameProperties: nil, infoFlagsOut: nil) { _, _, sample in
            if let format = sample.flatMap(CMSampleBufferGetFormatDescription) {
                var sps: UnsafePointer<UInt8>?
                var size = 0
                CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                    format, parameterSetIndex: 0, parameterSetPointerOut: &sps, parameterSetSizeOut: &size,
                    parameterSetCountOut: nil, nalUnitHeaderLengthOut: nil)
                is444 = TailRTCSession.spsIsChroma444(UnsafeBufferPointer(start: sps, count: size))
            }
            done.fulfill()
        }
        VTCompressionSessionCompleteFrames(encoder, untilPresentationTimeStamp: .invalid)
        wait(for: [done], timeout: 5)
        return is444
    }
}
