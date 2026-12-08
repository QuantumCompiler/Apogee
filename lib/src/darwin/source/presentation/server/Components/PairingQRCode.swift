import CoreImage
import CoreImage.CIFilterBuiltins
import PresentationStyles
import SwiftUI

/// The pairing offer's QR code (GUI 10d; 10a's native-controls row): drawn
/// by the Mac with CoreImage's `CIQRCodeGenerator` over the payload's exact
/// bytes (62h's `qr_payload`), in memory -- never written to disk, never
/// shown as text.
struct PairingQRCode: View {
    let payload: String

    var body: some View {
        if let image = Self.image(for: payload) {
            Image(decorative: image, scale: 1)
                .interpolation(.none)
                .resizable()
                .scaledToFit()
                .accessibilityLabel("QR code to scan")
        } else {
            Text("The QR code couldn’t be drawn: type the code.")
                .font(.apogeeSmall)
                .foregroundStyle(Palette.textTertiary)
        }
    }

    /// The code as an image, each module `scale` points square: black on
    /// white with a quiet zone, as a camera reads it best.
    static func image(for payload: String, scale: CGFloat = 8) -> CGImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(payload.utf8)
        filter.correctionLevel = "M"
        guard let output = filter.outputImage?.transformed(by: CGAffineTransform(scaleX: scale, y: scale)) else { return nil }
        return CIContext(options: [.useSoftwareRenderer: true]).createCGImage(output, from: output.extent)
    }
}

#if DEBUG
#Preview("QR code: the pairing offer's payload") {
    PairingQRCode(payload: ServerPreview.pairPayload)
        .frame(width: 160, height: 160)
        .padding()
}
#endif
