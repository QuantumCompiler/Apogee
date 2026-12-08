import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess

/// One of the window's reads: its document, typed; the refusal of a word an
/// older `apogee` lacks, which the window answers with its fallback line
/// and never as an error; or another failure, in the CLI's words.
public enum ServerRead<Value: Sendable & Equatable>: Sendable, Equatable {
    case read(Value)
    case older
    case failed(String)

    /// The value, when it was read.
    public var value: Value? {
        if case .read(let value) = self { value } else { nil }
    }

    /// The read, its value made into another.
    public func map<Other: Sendable & Equatable>(_ transform: (Value) -> Other) -> ServerRead<Other> {
        switch self {
        case .read(let value): .read(transform(value))
        case .older: .older
        case .failed(let words): .failed(words)
        }
    }

    /// Whether `exit` and `stderr` are an older `apogee` refusing a word it
    /// does not have: CLI11's exit 109, "The following arguments were not
    /// expected" -- `serve status` against 0.2.0 (the spike's probe).
    public static func isOlder(exit: ChildExit, stderr: String) -> Bool {
        exit.reason == .exited && exit.status == 109 && stderr.contains("The following arguments were not expected")
    }

    /// A read's outcome, as the window keeps it.
    public init(_ outcome: ReadOutcome, decode: (ReadDocument) -> Value) {
        switch outcome {
        case .document(let document): self = .read(decode(document))
        case .failed(let exit, let tail) where Self.isOlder(exit: exit, stderr: tail.text): self = .older
        default: self = .failed(outcome.failure ?? "apogee said nothing")
        }
    }
}

/// The window's reads over the local binary, each through the runner it is
/// handed -- one over this Mac's process spawner in the app, never a
/// server's connection (GUI 10b).
public struct ServerReader: Sendable {
    let runner: any CommandRunning
    let binary: URL

    public init(runner: any CommandRunning, binary: URL) {
        self.runner = runner
        self.binary = binary
    }

    public func status() async -> ServerRead<ServeStatus> {
        ServerRead(await runner.read(binary: binary, ServerVerbs.status), decode: ServeStatus.init(document:))
    }

    public func service() async -> ServerRead<ServeService> {
        ServerRead(await runner.read(binary: binary, ServerVerbs.service), decode: ServeService.init(document:))
    }

    public func settings() async -> ServerRead<ServeSettings> {
        ServerRead(await runner.read(binary: binary, ServerVerbs.settings), decode: ServeSettings.init(document:))
    }

    /// The verbs the binary has under `family`, as its completion answers
    /// them, flags dropped; none when it does not answer.
    public func verbs(of family: String) async -> Set<String> {
        guard case .done(let stdout) = await runner.command(binary: binary, ServerVerbs.verbs(of: family)) else { return [] }
        return ServerOffer.words(completion: stdout)
    }
}

/// Whether this Mac serves, as the local CLI says it (62a's meaning, the
/// window's way in): a server of this install runs or left its record, the
/// background service is installed, or the config holds a `serve` section of
/// its own -- the person's first opt-in, made at a prompt, never by the app.
/// Against a binary without `serve status` there is no offer, and nothing is
/// said.
public struct ServerOffer: Sendable, Equatable {
    public let serves: Bool
    /// What the offer was read from: each read it needed, the rest unread.
    public let status: ServerRead<ServeStatus>
    public let service: ServerRead<ServeService>?
    public let settings: ServerRead<ServeSettings>?

    public init(
        status: ServerRead<ServeStatus>, service: ServerRead<ServeService>? = nil, settings: ServerRead<ServeSettings>? = nil
    ) {
        self.status = status
        self.service = service
        self.settings = settings
        serves = Self.serves(status: status.value, service: service?.value, settings: settings?.value)
    }

    /// 62a's meaning over the three documents.
    public static func serves(status: ServeStatus?, service: ServeService?, settings: ServeSettings?) -> Bool {
        guard let status else { return false }
        if status.running || !status.servers.isEmpty { return true }
        if service?.installed == true { return true }
        return settings?.hasSection ?? false
    }

    /// The offer read: `serve status` first, and only when it shows no
    /// server, the service and then the config -- each a local read that
    /// creates nothing. An older binary's refusal of the first ends it.
    public static func read(_ reader: ServerReader) async -> ServerOffer {
        let status = await reader.status()
        guard let read = status.value else { return ServerOffer(status: status) }
        if serves(status: read, service: nil, settings: nil) { return ServerOffer(status: status) }
        let service = await reader.service()
        if service.value?.installed == true { return ServerOffer(status: status, service: service) }
        return ServerOffer(status: status, service: service, settings: await reader.settings())
    }

    /// The words a completion answer offers, flags and blank lines dropped.
    public static func words(completion stdout: String) -> Set<String> {
        Set(
            stdout.split(whereSeparator: \.isNewline)
                .map { String($0.split(separator: "\t").first ?? "").trimmingCharacters(in: .whitespaces) }
                .filter { !$0.isEmpty && !$0.hasPrefix("-") })
    }
}
