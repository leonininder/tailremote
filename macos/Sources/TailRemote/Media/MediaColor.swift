import AppKit
import ScreenCaptureKit
import VideoToolbox

struct MediaColor: Equatable {
    enum Gamut { case standard, displayP3, hdr10 }

    static let standard = MediaColor(gamut: .standard)
    static let displayP3 = MediaColor(gamut: .displayP3)
    static let hdr10 = MediaColor(gamut: .hdr10)

    var gamut: Gamut
    /// Capture BGRA so the encoder, not ScreenCaptureKit, produces full-resolution chroma.
    var chroma444 = false

    var pixelFormat: OSType {
        if chroma444 { return kCVPixelFormatType_32BGRA }
        return self == .hdr10 ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
            : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
    }
    var colorSpace: CFString {
        switch gamut {
        case .standard: return CGColorSpace.sRGB
        case .displayP3: return CGColorSpace.displayP3
        case .hdr10: return CGColorSpace.itur_2100_PQ
        }
    }
    var primaries: CFString {
        switch gamut {
        case .standard: return kCVImageBufferColorPrimaries_ITU_R_709_2
        case .displayP3: return kCVImageBufferColorPrimaries_P3_D65
        case .hdr10: return kCVImageBufferColorPrimaries_ITU_R_2020
        }
    }
    var transfer: CFString {
        self == .hdr10 ? kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ
            : kCVImageBufferTransferFunction_sRGB
    }
    var matrix: CFString {
        self == .hdr10 ? kCVImageBufferYCbCrMatrix_ITU_R_2020
            : kCVImageBufferYCbCrMatrix_ITU_R_709_2
    }

    @MainActor
    static func supportsHDR(_ displayID: CGDirectDisplayID) -> Bool {
        #if arch(arm64)
        if #available(macOS 15.0, *) {
            return NSScreen.screens.first {
                ($0.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value == displayID
            }.map { $0.maximumPotentialExtendedDynamicRangeColorComponentValue > 1 } ?? false
        }
        #endif
        return false
    }

    @MainActor
    static func capture(displayID: CGDirectDisplayID, hdr: Bool, chroma444: Bool = false) -> MediaColor {
        if hdr && supportsHDR(displayID) { return .hdr10 }
        return MediaColor(gamut: CGDisplayCopyColorSpace(displayID).isWideGamutRGB ? .displayP3 : .standard,
                          chroma444: chroma444)
    }

    init(gamut: Gamut, chroma444: Bool = false) {
        self.gamut = gamut
        self.chroma444 = chroma444 && gamut != .hdr10
    }

    init(configuration: SCStreamConfiguration) {
        self = configuration.pixelFormat == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
            ? .hdr10 : MediaColor(gamut: configuration.colorSpaceName == CGColorSpace.displayP3 ? .displayP3 : .standard,
                                  chroma444: configuration.pixelFormat == kCVPixelFormatType_32BGRA)
    }

    func apply(to config: SCStreamConfiguration) {
        if #available(macOS 15.0, *) {
            config.captureDynamicRange = self == .hdr10 ? .hdrCanonicalDisplay : .SDR
        }
        config.pixelFormat = pixelFormat
        config.colorSpaceName = colorSpace
        config.colorMatrix = matrix
    }

    func tag(_ buffer: CVPixelBuffer) {
        CVBufferSetAttachment(buffer, kCVImageBufferColorPrimariesKey, primaries, .shouldPropagate)
        CVBufferSetAttachment(buffer, kCVImageBufferTransferFunctionKey, transfer, .shouldPropagate)
        CVBufferSetAttachment(buffer, kCVImageBufferYCbCrMatrixKey, matrix, .shouldPropagate)
    }
}
