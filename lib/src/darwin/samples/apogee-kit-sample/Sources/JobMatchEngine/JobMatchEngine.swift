// JobMatchEngine: a job hunter's engine with Apogee as its AI back end, the
// worked example of reference/cli/apps.md (the CLI's 60d). Each task asks
// for typed data and gets it through structured output, a cover letter is
// grounded in the person's own documents, and a long search runs as a task.
// It imports ApogeeKit's modules and Foundation alone, and runs the same
// over a local binary or a paired server: the runner and the job starter
// decide which.
import BusinessJobs
import BusinessReads
import DataProtocol
import Foundation

public struct JobMatchEngine: Sendable {
    /// A job posting, as the model extracts it.
    public struct Posting: Codable, Sendable, Equatable {
        public var title: String
        public var company: String
        public var skills: [String]

        public init(title: String, company: String, skills: [String]) {
            (self.title, self.company, self.skills) = (title, company, skills)
        }
    }

    /// How well a posting fits the person, and why.
    public struct Match: Codable, Sendable, Equatable {
        public var score: Int
        public var reasons: [String]

        public init(score: Int, reasons: [String]) { (self.score, self.reasons) = (score, reasons) }
    }

    /// What a search says as it runs.
    public enum SearchProgress: Sendable, Equatable {
        case planned(String)
        case round(Int)
        case finished(status: String, reason: String)
        case failed(String)
    }

    /// Which backend answers each kind of request; `nil` is the config's default.
    public struct Models: Sendable {
        public var extraction: String?
        public var ranking: String?
        public var writing: String?
        public var searching: String?

        public init(extraction: String? = nil, ranking: String? = nil, writing: String? = nil, searching: String? = nil) {
            (self.extraction, self.ranking, self.writing, self.searching) = (extraction, ranking, writing, searching)
        }
    }

    static let postingSchema = JSONValue.parse(
        #"{"type":"object","properties":{"title":{"type":"string"},"company":{"type":"string"},"skills":{"type":"array","items":{"type":"string"}}},"required":["title","company","skills"]}"#
    )!
    static let matchSchema = JSONValue.parse(
        #"{"type":"object","properties":{"score":{"type":"integer","minimum":0,"maximum":100},"reasons":{"type":"array","items":{"type":"string"}}},"required":["score","reasons"]}"#
    )!

    let binary: URL
    let models: Models
    let runner: any CommandRunning
    let jobs: any JobStarting

    public init(binary: URL, models: Models = Models(), runner: any CommandRunning, jobs: any JobStarting) {
        (self.binary, self.models, self.runner, self.jobs) = (binary, models, runner, jobs)
    }

    /// The posting in `text`, as typed fields.
    public func extractPosting(_ text: String) async throws -> Posting {
        try await runner.complete(
            text, instructions: "Extract the job posting's title, company and skills.", backend: models.extraction,
            schema: Self.postingSchema, as: Posting.self, binary: binary)
    }

    /// How well `posting` fits `profile`, scored 0 to 100.
    public func rank(_ posting: Posting, against profile: String) async throws -> Match {
        let prompt = "Posting: \(posting.title) at \(posting.company), skills \(posting.skills.joined(separator: ", ")).\nProfile: \(profile)"
        return try await runner.complete(
            prompt, instructions: "Score how well the profile fits the posting.", backend: models.ranking,
            schema: Self.matchSchema, as: Match.self, binary: binary)
    }

    /// A cover letter's opening for `posting`, grounded in `collection`.
    public func generateApplication(for posting: Posting, groundedIn collection: String) async throws -> String {
        var options: [Argv.Option] = [.value("--rag", collection)]
        if let writing = models.writing { options.append(.value("-m", writing)) }
        let prompt = "Open a cover letter for \(posting.title) at \(posting.company)."
        let outcome = await runner.command(binary: binary, Argv.line(["complete"], options: options, names: [prompt]))
        guard case .done(let text) = outcome else { throw KitCallError.failed(outcome.failure ?? "") }
        return text.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// A long search, run as a task: its plan, its rounds and how it ended.
    public func searchJobs(_ goal: String) -> AsyncStream<SearchProgress> {
        var options: [Argv.Option] = [.value("--output-format", "stream-json")]
        if let searching = models.searching { options.append(.value("-m", searching)) }
        let job = jobs.startJob(binary: binary, arguments: Argv.line(["task", "run"], options: options, names: [goal]), streaming: true)
        return AsyncStream { continuation in
            let reading = Task {
                for await update in job.updates {
                    switch update {
                    case .event(.other(let type, let fields)) where type == "task_plan":
                        if let plan = fields["plan"]?.stringValue { continuation.yield(.planned(plan)) }
                    case .event(.other(let type, let fields)) where type == "task_round":
                        if fields["round"]?["outcome"]?.stringValue == "completed", let round = fields["round"]?["round"]?.intValue {
                            continuation.yield(.round(round))
                        }
                    case .event(.other(let type, let fields)) where type == "task_finished":
                        continuation.yield(.finished(
                            status: fields["status"]?.stringValue ?? "", reason: fields["reason"]?.stringValue ?? ""))
                    case .ended(let end) where !end.succeeded:
                        continuation.yield(.failed(end.detail ?? end.stderrTail.lastLine ?? "the search failed"))
                    default:
                        break
                    }
                }
                continuation.finish()
            }
            continuation.onTermination = { _ in reading.cancel() }
        }
    }
}
