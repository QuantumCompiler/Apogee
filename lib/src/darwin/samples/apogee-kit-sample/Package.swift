// swift-tools-version: 6.2
// The smallest client of ApogeeKit (GUI 7d): it depends on the package by
// path, the way a program outside this repository depends on it by URL, and
// imports nothing but the kit's modules and Foundation. The layering check
// holds it to that.
import PackageDescription

let package = Package(
    name: "apogee-kit-sample",
    platforms: [.macOS("27.0")],
    dependencies: [
        .package(name: "ApogeeKit", path: "../../../../..")
    ],
    targets: [
        .executableTarget(
            name: "apogee-kit-sample",
            dependencies: [.product(name: "ApogeeKit", package: "ApogeeKit")],
            path: "Sources/apogee-kit-sample"
        ),
        .testTarget(
            name: "apogee-kit-sampleTests",
            dependencies: ["apogee-kit-sample"],
            path: "Tests/apogee-kit-sampleTests"
        ),
    ],
    swiftLanguageModes: [.v6]
)
