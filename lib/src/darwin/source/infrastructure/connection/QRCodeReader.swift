import Foundation
import ImageIO
import Vision

/// Reads a QR code's text from an image file -- a screenshot, a dropped
/// photo, a picture from Continuity Camera (GUI 7a): the pairing offer the
/// server's `apogee devices pair` draws. Through the Vision framework, on
/// this Mac, with nothing sent anywhere.
public enum QRCodeReader {
    /// The text of every QR code in the image at `url`, in the order Vision
    /// found them; empty when it holds none. Throws when the file is no image.
    public static func codes(in url: URL) throws -> [String] {
        guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
            let image = CGImageSourceCreateImageAtIndex(source, 0, nil)
        else {
            throw QRCodeReaderError(message: "\(url.lastPathComponent) is not an image the app can read")
        }
        let request = VNDetectBarcodesRequest()
        request.symbologies = [.qr]
        try VNImageRequestHandler(cgImage: image).perform([request])
        return (request.results ?? []).compactMap(\.payloadStringValue)
    }
}

/// Why an image could not be read.
public struct QRCodeReaderError: Error, Equatable, CustomStringConvertible {
    public let message: String
    public var description: String { message }
}
