import Foundation

/// One HTTP request to a server's harness plane (the CLI's 59a, 59d).
public struct HTTPExchange: Sendable, Equatable {
    public let method: String
    /// `/v1/harness/run`.
    public let path: String
    public let query: [URLQueryItem]
    /// A JSON body, when there is one.
    public let body: Data?

    public init(method: String, path: String, query: [URLQueryItem] = [], body: Data? = nil) {
        self.method = method
        self.path = path
        self.query = query
        self.body = body
    }
}

/// A server's answer: its status and its body.
public struct HTTPAnswer: Sendable, Equatable {
    public let status: Int
    public let body: Data

    public init(status: Int, body: Data) {
        self.status = status
        self.body = body
    }

    /// The server's own words for a refusal: its `error.message`, or the
    /// body as text.
    public var message: String {
        if let object = try? JSONSerialization.jsonObject(with: body) as? [String: Any],
            let error = object["error"] as? [String: Any], let message = error["message"] as? String
        {
            return message
        }
        let text = String(decoding: body, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
        return text.isEmpty ? "HTTP \(status)" : text
    }

    /// The refusal's `error.type` (`runs_as_job`, `refused_remotely`), if any.
    public var errorType: String? {
        guard let object = try? JSONSerialization.jsonObject(with: body) as? [String: Any],
            let error = object["error"] as? [String: Any]
        else { return nil }
        return error["type"] as? String
    }
}

/// How a message channel ended.
public enum ChannelEnd: Sendable, Equatable {
    /// The server closed it as a close is meant: `reason` is its close
    /// frame's (`the session ended`), or empty.
    case closed(reason: String)
    /// It was lost: the network, a timeout, the server gone.
    case dropped(String)
}

/// A WebSocket to a server: one text message per JSONL line, with no newline
/// (the CLI's 59b).
public protocol MessageChannel: AnyObject, Sendable {
    /// Every message, in order; finished when the channel ends.
    var messages: AsyncStream<String> { get }
    func send(_ text: String) async throws
    /// Closes it from this side, as a close is meant.
    func close()
    /// How it ended, once `messages` has finished.
    func end() async -> ChannelEnd
}

/// Why a server could not be reached, or would not answer.
public enum ConnectionError: Error, Equatable, CustomStringConvertible {
    /// The server presented a certificate whose pin is not the one paired:
    /// nothing was sent to it.
    case wrongPin(expected: String, presented: String)
    /// No connection: the network's or the system's words.
    case unreachable(String)
    /// The server answered `401`: it does not admit this device.
    case notAdmitted(String)

    public var description: String {
        switch self {
        case .wrongPin(let expected, let presented):
            "the server presented the pin \(CertificatePin.firstGroups(of: presented)), not the paired \(CertificatePin.firstGroups(of: expected)) -- nothing was sent to it"
        case .unreachable(let reason): reason
        case .notAdmitted(let said): "the server does not admit this Mac (\(said)) -- pair it again"
        }
    }
}

/// How the app talks to a paired server: HTTP requests, a stream of
/// server-sent events, and a WebSocket -- each over TLS held to the endpoint's
/// pin, with its token as the bearer header. The app's is
/// `URLSessionTransport`; a test hands in a scripted one with no socket.
public protocol ConnectionTransport: Sendable {
    func request(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> HTTPAnswer
    /// A server-sent event stream: each event's `data`, in order.
    func events(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> AsyncThrowingStream<String, any Error>
    /// The WebSocket at `path`.
    func open(_ path: String, to endpoint: ServerEndpoint) async throws -> any MessageChannel
    /// What the server at `host:port` presents -- its certificate's name and
    /// pin -- with nothing sent and nothing trusted.
    func identify(host: String, port: Int) async throws -> ServerIdentity
}
