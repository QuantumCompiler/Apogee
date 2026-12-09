// apogee-kit-sample: find an `apogee`, print its version, list its models,
// and run one chat turn on a backend -- through ApogeeKit, the way any
// program that drives the CLI does (GUI 7d).
//
//     apogee-kit-sample [--binary PATH] [--backend NAME] [--prompt TEXT]
//
// With no `--binary` it looks where the Mac app looks. With no `--backend`
// it stops after the model list.
import BusinessReads
import BusinessSession
import DataDiscovery
import DataProtocol
import Foundation
import InfrastructureProcess

struct Options {
    var binary: URL?
    var backend: String?
    var prompt = "Say hello in five words."

    init(_ arguments: [String]) throws {
        var rest = arguments[...]
        while let flag = rest.popFirst() {
            guard let value = rest.popFirst() else { throw Failure("\(flag) needs a value") }
            switch flag {
            case "--binary": binary = URL(fileURLWithPath: value)
            case "--backend": backend = value
            case "--prompt": prompt = value
            default: throw Failure("unknown option \(flag)")
            }
        }
    }
}

struct Failure: Error, CustomStringConvertible {
    let description: String
    init(_ description: String) { self.description = description }
}

func run() async throws {
    let options = try Options(Array(CommandLine.arguments.dropFirst()))
    let override = options.binary
    // The sample names itself: the CLI writes this name in its log.
    let client = ApogeeClient(
        identity: ClientIdentity(name: "apogee-kit-sample", version: "1.0"), spawner: ProcessSpawner(),
        binaryOverride: { override }, home: FileManager.default.homeDirectoryForCurrentUser)

    guard case .found(let binary, _) = await client.locateBinary() else {
        throw Failure("no apogee binary found; pass --binary PATH")
    }
    print(binary.versionLine)

    switch await ReadRunner(spawner: ProcessSpawner()).run(binary: binary.url, ["models", "list"]) {
    case .document(let document):
        let rows = ModelRow.list(from: document)
        print("models: \(rows.count)")
        for row in rows { print("  \(row.backend)  \(row.model)") }
    case .failed(_, let stderr), .undecodable(_, let stderr), .timedOut(_, let stderr):
        throw Failure("models list failed: \(stderr.text)")
    case .couldNotStart(let reason):
        throw Failure("models list could not start: \(reason)")
    }

    guard let backend = options.backend else { return }
    let session = client.startChat(
        binary: binary.url, launch: ChatLaunch(tools: false, settings: RunSettings(model: backend)))
    _ = try await session.send(user: options.prompt)
    var answered = false
    for await event in session.events {
        switch event {
        case .event(let event):
            switch event.kind {
            case .answerDelta(let chunk):
                print(chunk, terminator: "")
            case .result:
                print()
                answered = true
                await session.close()
            case .error(let message):
                throw Failure(message)
            default:
                break
            }
        case .ended(let end):
            if !answered { throw Failure(end.message) }
        }
    }
}

do {
    try await run()
} catch {
    FileHandle.standardError.write(Data("apogee-kit-sample: \(error)\n".utf8))
    exit(1)
}
