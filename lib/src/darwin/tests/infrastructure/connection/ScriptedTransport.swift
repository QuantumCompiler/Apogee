import Foundation
import InfrastructureConnection
import Synchronization

/// A channel the test drives: what the server says, when it ends, and what
/// the app sent it.
final class ScriptedChannel: MessageChannel, @unchecked Sendable {
    let messages: AsyncStream<String>
    private let continuation: AsyncStream<String>.Continuation
    private let kept = Mutex<(sent: [String], ending: ChannelEnd?)>(([], nil))
    /// Called on each line the app sends, to answer it.
    let onSend: @Sendable (String, ScriptedChannel) -> Void

    init(onSend: @escaping @Sendable (String, ScriptedChannel) -> Void = { _, _ in }) {
        (messages, continuation) = AsyncStream.makeStream(of: String.self)
        self.onSend = onSend
    }

    var sent: [String] { kept.withLock { $0.sent } }

    func say(_ lines: String...) { lines.forEach { continuation.yield($0) } }

    /// The server ends it.
    func finish(_ end: ChannelEnd) {
        kept.withLock { $0.ending = $0.ending ?? end }
        continuation.finish()
    }

    func send(_ text: String) async throws {
        kept.withLock { $0.sent.append(text) }
        onSend(text, self)
    }

    func close() { finish(.closed(reason: "")) }

    func end() async -> ChannelEnd { kept.withLock { $0.ending } ?? .dropped("gone") }
}

/// A transport with no socket: each `open` hands out the next scripted
/// channel (or throws), each request is answered by `answer`, each event
/// stream by `events`. Records every request.
final class ScriptedTransport: ConnectionTransport, @unchecked Sendable {
    private let kept = Mutex<(channels: [Result<ScriptedChannel, ConnectionError>], requests: [HTTPExchange], opened: Int, endpoints: [ServerEndpoint])>(([], [], 0, []))
    var answer: @Sendable (HTTPExchange) -> HTTPAnswer = { _ in HTTPAnswer(status: 404, body: Data()) }
    var events: @Sendable (HTTPExchange) -> Result<[String], ConnectionError> = { _ in .success([]) }
    var identity: Result<ServerIdentity, ConnectionError> = .failure(.unreachable("no server"))

    init(channels: [Result<ScriptedChannel, ConnectionError>] = []) {
        kept.withLock { $0.channels = channels }
    }

    var requests: [HTTPExchange] { kept.withLock { $0.requests } }
    var opened: Int { kept.withLock { $0.opened } }
    var endpoints: [ServerEndpoint] { kept.withLock { $0.endpoints } }

    func request(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> HTTPAnswer {
        kept.withLock { $0.requests.append(exchange); $0.endpoints.append(endpoint) }
        return answer(exchange)
    }

    func events(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> AsyncThrowingStream<String, any Error> {
        kept.withLock { $0.requests.append(exchange); $0.endpoints.append(endpoint) }
        let lines = try events(exchange).get()
        return AsyncThrowingStream { continuation in
            lines.forEach { continuation.yield($0) }
            continuation.finish()
        }
    }

    func open(_ path: String, to endpoint: ServerEndpoint) async throws -> any MessageChannel {
        let next = kept.withLock { kept -> Result<ScriptedChannel, ConnectionError> in
            kept.opened += 1
            kept.endpoints.append(endpoint)
            return kept.channels.isEmpty ? .failure(.unreachable("no more connections")) : kept.channels.removeFirst()
        }
        return try next.get()
    }

    func identify(host: String, port: Int) async throws -> ServerIdentity { try identity.get() }
}

/// The JSON object a line holds.
func object(_ line: String) -> [String: Any] {
    (try? JSONSerialization.jsonObject(with: Data(line.utf8))) as? [String: Any] ?? [:]
}

/// A JSON body as an object.
func object(_ data: Data?) -> [String: Any] {
    data.flatMap { (try? JSONSerialization.jsonObject(with: $0)) as? [String: Any] } ?? [:]
}

func answer(_ status: Int, _ json: String) -> HTTPAnswer { HTTPAnswer(status: status, body: Data(json.utf8)) }
