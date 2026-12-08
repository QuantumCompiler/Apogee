import Foundation
import Security
import Synchronization

/// The app's transport to a paired server (GUI 7a): Foundation's URL loading
/// system, every connection's certificate held to the endpoint's pin and
/// nothing else, the token as the bearer header and nowhere else, no cookie,
/// no cache, no credential storage.
///
/// Built only when a server is paired and in use: with none, nothing of it
/// exists and no connection is attempted (the anti-goal: standalone never
/// needs a server).
public struct URLSessionTransport: ConnectionTransport {
    /// How long a request may wait for the server to answer at all.
    public let requestTimeout: TimeInterval

    public init(requestTimeout: TimeInterval = 150) {
        self.requestTimeout = requestTimeout
    }

    private func session(pin: String?, seen: PresentedCertificate? = nil) -> (URLSession, PinningDelegate) {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.httpCookieStorage = nil
        configuration.urlCache = nil
        configuration.urlCredentialStorage = nil
        configuration.httpShouldSetCookies = false
        configuration.timeoutIntervalForRequest = requestTimeout
        configuration.waitsForConnectivity = false
        let delegate = PinningDelegate(pin: pin, seen: seen)
        return (URLSession(configuration: configuration, delegate: delegate, delegateQueue: nil), delegate)
    }

    private func urlRequest(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) throws -> URLRequest {
        guard let url = endpoint.url(exchange.path, query: exchange.query) else {
            throw ConnectionError.unreachable("\(endpoint.authority) is not an address the app can reach")
        }
        var request = URLRequest(url: url)
        request.httpMethod = exchange.method
        request.httpBody = exchange.body
        if exchange.body != nil {
            request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        }
        if let token = endpoint.token {
            request.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        }
        return request
    }

    public func request(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> HTTPAnswer {
        let request = try urlRequest(exchange, to: endpoint)
        let (session, delegate) = session(pin: endpoint.pin)
        defer { session.finishTasksAndInvalidate() }
        do {
            let (data, response) = try await session.data(for: request)
            return HTTPAnswer(status: (response as? HTTPURLResponse)?.statusCode ?? 0, body: data)
        } catch {
            throw delegate.explain(error, expected: endpoint.pin)
        }
    }

    public func events(_ exchange: HTTPExchange, to endpoint: ServerEndpoint) async throws -> AsyncThrowingStream<String, any Error> {
        var request = try urlRequest(exchange, to: endpoint)
        request.setValue("text/event-stream", forHTTPHeaderField: "Accept")
        request.timeoutInterval = 60
        let (session, delegate) = session(pin: endpoint.pin)
        let bytes: URLSession.AsyncBytes
        let response: URLResponse
        do {
            (bytes, response) = try await session.bytes(for: request)
        } catch {
            session.invalidateAndCancel()
            throw delegate.explain(error, expected: endpoint.pin)
        }
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        if status != 200 {
            var body = Data()
            for try await byte in bytes.prefix(64 * 1024) { body.append(byte) }
            session.invalidateAndCancel()
            let answer = HTTPAnswer(status: status, body: body)
            throw status == 401 ? ConnectionError.notAdmitted(answer.message) : ConnectionError.unreachable(answer.message)
        }
        let pin = endpoint.pin
        return AsyncThrowingStream { continuation in
            let task = Task {
                do {
                    for try await line in bytes.lines where line.hasPrefix("data:") {
                        var data = line.dropFirst(5)
                        if data.first == " " { data = data.dropFirst() }
                        continuation.yield(String(data))
                    }
                    continuation.finish()
                } catch {
                    continuation.finish(throwing: delegate.explain(error, expected: pin))
                }
                session.invalidateAndCancel()
            }
            continuation.onTermination = { _ in
                task.cancel()
                session.invalidateAndCancel()
            }
        }
    }

    public func open(_ path: String, to endpoint: ServerEndpoint) async throws -> any MessageChannel {
        guard let url = endpoint.url(path, scheme: "wss") else {
            throw ConnectionError.unreachable("\(endpoint.authority) is not an address the app can reach")
        }
        var request = URLRequest(url: url)
        if let token = endpoint.token {
            request.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        }
        let (session, delegate) = session(pin: endpoint.pin)
        let task = session.webSocketTask(with: request)
        let channel = WebSocketChannel(task: task, session: session, delegate: delegate, pin: endpoint.pin)
        delegate.channel = channel
        task.resume()
        try await channel.opened()
        return channel
    }

    public func identify(host: String, port: Int) async throws -> ServerIdentity {
        let endpoint = ServerEndpoint(host: host, port: port, pin: "", token: nil)
        let seen = PresentedCertificate()
        let (session, _) = session(pin: nil, seen: seen)
        defer { session.invalidateAndCancel() }
        guard let url = endpoint.url("/health") else {
            throw ConnectionError.unreachable("\(endpoint.authority) is not an address the app can reach")
        }
        do {
            _ = try await session.data(from: url)
        } catch {
            if let identity = seen.identity { return identity }
            throw ConnectionError.unreachable("could not reach \(endpoint.authority): \(error.localizedDescription)")
        }
        if let identity = seen.identity { return identity }
        throw ConnectionError.unreachable("\(endpoint.authority) does not speak TLS: a server reached from another machine does")
    }
}

/// The certificate a probe saw, kept for `identify`.
final class PresentedCertificate: Sendable {
    private let kept = Mutex<ServerIdentity?>(nil)
    var identity: ServerIdentity? { kept.withLock { $0 } }
    func see(_ identity: ServerIdentity) { kept.withLock { $0 = identity } }
}

/// Holds every connection's server certificate to the pin: a match is the
/// whole of the trust; anything else is refused before a byte of the request
/// is sent. With no pin -- `identify`'s probe -- the certificate is read and
/// the connection refused all the same.
final class PinningDelegate: NSObject, URLSessionTaskDelegate, URLSessionWebSocketDelegate, @unchecked Sendable {
    private let pin: String?
    private let seen: PresentedCertificate?
    private let presented = Mutex<String?>(nil)
    weak var channel: WebSocketChannel?

    init(pin: String?, seen: PresentedCertificate?) {
        self.pin = pin
        self.seen = seen
    }

    func urlSession(
        _ session: URLSession, didReceive challenge: URLAuthenticationChallenge
    ) async -> (URLSession.AuthChallengeDisposition, URLCredential?) {
        guard challenge.protectionSpace.authenticationMethod == NSURLAuthenticationMethodServerTrust,
            let trust = challenge.protectionSpace.serverTrust,
            let chain = SecTrustCopyCertificateChain(trust) as? [SecCertificate], let leaf = chain.first,
            let presentedPin = CertificatePin.pin(ofCertificate: SecCertificateCopyData(leaf) as Data)
        else { return (.cancelAuthenticationChallenge, nil) }
        presented.withLock { $0 = presentedPin }
        if let seen {
            let name = SecCertificateCopySubjectSummary(leaf) as String? ?? "an unnamed certificate"
            seen.see(ServerIdentity(name: name, pin: presentedPin))
            return (.cancelAuthenticationChallenge, nil)
        }
        guard let pin, presentedPin == pin else { return (.cancelAuthenticationChallenge, nil) }
        return (.useCredential, URLCredential(trust: trust))
    }

    func urlSession(
        _ session: URLSession, task: URLSessionTask, didReceive challenge: URLAuthenticationChallenge
    ) async -> (URLSession.AuthChallengeDisposition, URLCredential?) {
        await urlSession(session, didReceive: challenge)
    }

    /// An error as the person reads it: a pin that did not match is said as
    /// such, never as a vague failure.
    func explain(_ error: any Error, expected: String) -> ConnectionError {
        if let presented = presented.withLock({ $0 }), presented != expected {
            return .wrongPin(expected: expected, presented: presented)
        }
        return .unreachable(error.localizedDescription)
    }

    func urlSession(
        _ session: URLSession, webSocketTask: URLSessionWebSocketTask, didOpenWithProtocol protocol: String?
    ) {
        channel?.didOpen()
    }

    func urlSession(
        _ session: URLSession, webSocketTask: URLSessionWebSocketTask,
        didCloseWith closeCode: URLSessionWebSocketTask.CloseCode, reason: Data?
    ) {
        channel?.didClose(code: closeCode, reason: reason.map { String(decoding: $0, as: UTF8.self) } ?? "")
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: (any Error)?) {
        guard let channel else { return }
        let explained = error.map { explain($0, expected: pin ?? "") }
        if let response = task.response as? HTTPURLResponse, response.statusCode == 401 {
            channel.didFail(.notAdmitted("401"))
        } else if let explained {
            channel.didFail(explained)
        } else {
            channel.didFail(.unreachable("the connection closed"))
        }
    }
}

/// A WebSocket held by its task: messages received in a loop, sent in order.
final class WebSocketChannel: MessageChannel, @unchecked Sendable {
    let messages: AsyncStream<String>
    private let continuation: AsyncStream<String>.Continuation
    private let task: URLSessionWebSocketTask
    private let session: URLSession
    private let delegate: PinningDelegate
    private let pin: String

    private struct State {
        var opened = false
        var ended: ChannelEnd?
        var openWaiter: CheckedContinuation<Void, any Error>?
        var endWaiters: [CheckedContinuation<ChannelEnd, Never>] = []
        var failure: ConnectionError?
    }

    private let state = Mutex(State())

    init(task: URLSessionWebSocketTask, session: URLSession, delegate: PinningDelegate, pin: String) {
        (messages, continuation) = AsyncStream.makeStream(of: String.self)
        self.task = task
        self.session = session
        self.delegate = delegate
        self.pin = pin
    }

    func opened() async throws {
        try await withCheckedThrowingContinuation { (waiter: CheckedContinuation<Void, any Error>) in
            let ready = state.withLock { state -> Result<Void, any Error>? in
                if state.opened { return .success(()) }
                if let failure = state.failure { return .failure(failure) }
                state.openWaiter = waiter
                return nil
            }
            if let ready { waiter.resume(with: ready) }
        }
    }

    func didOpen() {
        let waiter = state.withLock { state -> CheckedContinuation<Void, any Error>? in
            state.opened = true
            defer { state.openWaiter = nil }
            return state.openWaiter
        }
        waiter?.resume()
        receive()
    }

    private func receive() {
        task.receive { [weak self] result in
            guard let self else { return }
            switch result {
            case .success(.string(let text)):
                continuation.yield(text)
                receive()
            case .success(.data(let data)):
                continuation.yield(String(decoding: data, as: UTF8.self))
                receive()
            case .success:
                receive()
            case .failure(let error):
                finish(.dropped(error.localizedDescription))
            }
        }
    }

    func didClose(code: URLSessionWebSocketTask.CloseCode, reason: String) {
        finish(code == .normalClosure || code == .goingAway ? .closed(reason: reason) : .dropped("closed with code \(code.rawValue): \(reason)"))
    }

    func didFail(_ error: ConnectionError) {
        let waiter = state.withLock { state -> CheckedContinuation<Void, any Error>? in
            state.failure = state.failure ?? error
            defer { state.openWaiter = nil }
            return state.openWaiter
        }
        waiter?.resume(throwing: error)
        finish(.dropped(error.description))
    }

    private func finish(_ end: ChannelEnd) {
        let waiters = state.withLock { state -> [CheckedContinuation<ChannelEnd, Never>]? in
            guard state.ended == nil else { return nil }
            state.ended = end
            defer { state.endWaiters = [] }
            return state.endWaiters
        }
        guard let waiters else { return }
        continuation.finish()
        waiters.forEach { $0.resume(returning: end) }
        session.invalidateAndCancel()
    }

    func send(_ text: String) async throws {
        try await task.send(.string(text))
    }

    func close() {
        task.cancel(with: .normalClosure, reason: nil)
        finish(.closed(reason: ""))
    }

    func end() async -> ChannelEnd {
        await withCheckedContinuation { waiter in
            let ended = state.withLock { state -> ChannelEnd? in
                if let ended = state.ended { return ended }
                state.endWaiters.append(waiter)
                return nil
            }
            if let ended { waiter.resume(returning: ended) }
        }
    }
}
