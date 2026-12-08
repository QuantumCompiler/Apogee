import BusinessJobs
import BusinessReads
import Foundation
import Observation

/// The Code graph place: search a graph, see the neighbourhood laid out,
/// explain a node, walk to its neighbours, rebuild -- and, since GUI 4k,
/// export it, save its report, dedupe it and delete it.
///
/// SwiftUI-free (ADR 0002). Documents in, views out: every picture is the
/// graph reads' documents (`graph stats | query | explain`), refreshed on
/// coming into view and after a rebuild; the layout is arithmetic here over
/// the nodes a document counted, never an unbounded walk.
@MainActor
@Observable
public final class GraphViewModel {
    /// A format `graph export` writes -- never a server, never a model call.
    public enum ExportFormat: String, CaseIterable, Identifiable, Sendable {
        /// One self-contained page that opens offline.
        case html
        /// Every entity and relation, uncapped, for graph tooling.
        case graphml
        /// A flowchart for docs.
        case mermaid

        public var id: String { rawValue }

        /// The verb that exports it: `graph export <format>`.
        public var command: [String] {
            switch self {
            case .html: ["graph", "export", "html"]
            case .graphml: ["graph", "export", "graphml"]
            case .mermaid: ["graph", "export", "mermaid"]
            }
        }

        /// The extension the CLI's own default file takes (`<graph>.html`,
        /// `.graphml`, `.mmd`).
        public var fileExtension: String {
            switch self {
            case .html: "html"
            case .graphml: "graphml"
            case .mermaid: "mmd"
            }
        }

        public var title: String {
            switch self {
            case .html: "HTML page"
            case .graphml: "GraphML"
            case .mermaid: "Mermaid diagram"
            }
        }
    }

    /// Where a dedupe stands: its dry run first, the merge only on the
    /// person's word.
    public enum Dedupe: Equatable, Sendable {
        /// `graph dedupe <graph> --dry-run` running.
        case planning
        /// What the dry run printed: the merge groups, or why there are none
        /// -- an older binary's text.
        case planned(String)
        /// The dry run's plan, as its document states it (the CLI's M31).
        case found(DedupePlan)
        /// The merge running, supervised.
        case merging
        /// What the merge printed.
        case merged(String)
        /// Why it could not run, in the CLI's words.
        case failed(String)
    }

    /// What the CLI said of a finished build, update, communities or merge on
    /// stderr, in its house voice, word for word -- a collection it could
    /// not register, `graph.enabled` it could not set, a source tree gone --
    /// kept for the graph the run named, and shown while that graph is the
    /// one chosen, until Dismiss, the next run, another graph chosen, or a
    /// read that no longer lists its graph; never on a node's selection (GUI
    /// M22). Its toasts -- the run's last line, and a dropped node's -- stay
    /// apart.
    public struct DoneNotes: Equatable, Sendable {
        /// The graph the run named.
        public let graph: String
        /// The card's title: which run said them.
        public let title: String
        /// What the run said, as `JobNotes` kept it.
        public let notes: JobNotes

        /// The notes `notes` of a run on `graph`, under `title`.
        public init(graph: String, title: String, notes: JobNotes) {
            self.graph = graph
            self.title = title
            self.notes = notes
        }
    }

    /// The graphs this machine has built, as the binary names them.
    public private(set) var graphs: [String] = []
    public private(set) var graph: String?
    public private(set) var stats: GraphStats?
    /// A built collection graph's report (`graph report --output-format json`):
    /// its summary, communities, decisions and busiest entities -- no model.
    public private(set) var report: GraphReport?
    public var question = ""
    public private(set) var result: GraphQuery?
    public private(set) var layout = GraphLayout(nodes: [], edges: [])
    public private(set) var selected: String?
    public private(set) var explain: GraphExplain?
    public private(set) var failure: String?
    /// A rebuild or a first build running now.
    public private(set) var building: JobProgress?
    /// The last run's notes, for its graph (GUI M22).
    public private(set) var doneNotes: DoneNotes?
    /// The dedupe shown: its dry run, then its merge.
    public private(set) var dedupe: Dedupe?
    /// The graph whose delete waits on the person's word.
    public var pendingDelete: String?
    /// A command running now -- an export, a report saved, a delete -- by
    /// what it is doing.
    public private(set) var working: String?
    /// Why the last of those didn't work -- or why a clicked node could not
    /// be explained -- in the CLI's words: said apart from the graph's reads,
    /// which the place draws (GUI 6h: an explain's failure is the explain's,
    /// never the canvas's `failure`).
    public private(set) var problem: String?
    public var say: (@MainActor (String) -> Void)?
    /// The binary's vocabulary date, as the app read it at launch
    /// (`__machine-schema`, the session library's): from the CLI's M31 the
    /// dedupe's dry run is asked as its document first (GUI M15).
    public var vocabulary: @MainActor () -> String? = { nil }
    /// Writes what a server printed into the file the person picked on this
    /// device (GUI 7c): an export or a report from a server is saved here,
    /// since its own `-o` would write on the server.
    public var write: @MainActor (String, URL) throws -> Void = { text, file in
        try text.write(to: file, atomically: true, encoding: .utf8)
    }

    /// Where the place's reads and runs go (GUI 7c).
    public var reach: Reach { Reach(binary: binary) }

    private let runner: any CommandRunning
    private let starter: any JobStarting
    private var binary: URL?
    private var job: (any JobRunning)?
    /// The clicked node whose explain refusal `problem` says: the selection
    /// that refusal's alert takes with it when it goes -- its OK, Clear, or
    /// another act's line in its place -- so a refused node never stays
    /// highlighted with no card to close (GUI 6h).
    private var refused: String?

    public init(runner: any CommandRunning, starter: any JobStarting) {
        self.runner = runner
        self.starter = starter
    }

    public func connect(binary: URL?) async {
        self.binary = binary
        await refresh()
    }

    public func appeared() async {
        await refresh()
    }

    /// The graphs (the binary's own completion of a graph's name -- no read
    /// lists them -- asked after `--`, so every name it completes is kept
    /// as written, a dash-led one too: GUI M21), the chosen one's counts,
    /// and the question asked again;
    /// a node explained before that the graph no longer explains -- one a
    /// Rebuild removed -- dropped, the CLI's line said once (GUI 6h).
    public func refresh() async {
        if let dropped = await reread() { say?(dropped) }
    }

    /// `refresh()`'s reads; the CLI's line for a selected node it could no
    /// longer explain, for the caller to say -- last, after its own line, so
    /// the toast that stays is the one saying why the card went.
    ///
    /// The re-run search keeps the canvas. A re-explain that fails, whatever
    /// the reason, drops the selection and its card, so no later refresh
    /// asks again and raises the same line: the node is explained again by
    /// a click, never by a refresh. A clicked node whose refusal the alert
    /// still says is not asked again at all -- the alert already says why.
    private func reread() async -> String? {
        guard let binary else {
            failure = "Apogee isn't installed, so there is no graph to read."
            return nil
        }
        if case .done(let names) = await runner.command(binary: binary, ["__complete", "graph", "stats", Argv.endOfOptions, ""]) {
            // One candidate a line, byte for byte -- ` sp` is a graph of its
            // own, never `sp`; a description, where one follows, after a tab.
            graphs = names.split(whereSeparator: \.isNewline)
                .map { String($0.split(separator: "\t", maxSplits: 1, omittingEmptySubsequences: false).first ?? "") }
                .filter { !$0.isEmpty }
        }
        if graph == nil || !graphs.contains(graph!) { graph = graphs.first }
        // The notes go with their graph: when it is gone from the list. A
        // graph chosen while the run went keeps them for theirs, which the
        // card shows once that graph is chosen again (GUI M22).
        if let notes = doneNotes, !graphs.contains(notes.graph) { doneNotes = nil }
        guard let graph else {
            stats = nil
            result = nil
            return nil
        }
        let outcome = await runner.read(binary: binary, Argv.line(["graph", "stats"], names: [graph]))
        if let document = outcome.document {
            stats = GraphStats(document: document)
            failure = nil
        } else {
            failure = outcome.failure
        }
        if let stats, stats.isProse, stats.built {
            report = await runner.read(binary: binary, Argv.line(["graph", "report"], options: [.value("--graph", graph)])).document
                .flatMap(GraphReport.init)
        } else {
            report = nil
        }
        if result != nil { await search() }
        guard let selected, selected != refused, let why = await explain(selected) else { return nil }
        self.selected = nil
        explain = nil
        return why
    }

    public func choose(_ graph: String) async {
        if doneNotes?.graph != graph { doneNotes = nil }
        self.graph = graph
        result = nil
        selected = nil
        explain = nil
        layout = GraphLayout(nodes: [], edges: [])
        await refresh()
    }

    // MARK: - Reading

    /// `graph query --graph <graph> -- <question>`: the entities named and
    /// the neighbourhood around them, laid out. The question after `--`, so
    /// the binary never reads it as a flag (`Argv`, GUI 4g).
    public func search() async {
        let question = question.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let binary, let graph, !question.isEmpty else { return }
        let outcome = await runner.read(binary: binary, Argv.line(["graph", "query"], options: [.value("--graph", graph)], names: [question]))
        guard let document = outcome.document else {
            failure = outcome.failure
            return
        }
        failure = nil
        let result = GraphQuery(document: document)
        self.result = result
        layout = GraphLayout(nodes: result.nodes.map(\.name), edges: result.edges.map { ($0.from, $0.to) })
    }

    /// Explains a node: `graph explain --graph <graph> -- <name>` -- a name
    /// the graph gave it, which may begin with a dash (an Objective-C
    /// method's `-[Foo bar]`). A refusal is said in the `problem` alert, in
    /// the CLI's words, and the canvas kept; the node stays highlighted
    /// while the alert is up, and its OK drops the selection (GUI 6h).
    public func select(_ name: String) async {
        selected = name
        if let why = await explain(name) {
            problem = why
            refused = name
        }
    }

    /// `name`'s explain card, landing only while `name` is still the
    /// selection; why there is none, in the CLI's words -- the explain's own,
    /// never the canvas's `failure` (GUI 6h). nil once explained, or when
    /// another node was chosen meanwhile.
    private func explain(_ name: String) async -> String? {
        guard let binary, let graph else { return nil }
        let outcome = await runner.read(binary: binary, Argv.line(["graph", "explain"], options: [.value("--graph", graph)], names: [name]))
        guard selected == name else { return nil }
        if let document = outcome.document, let explained = GraphExplain(document: document) {
            explain = explained
            return nil
        }
        explain = nil
        return outcome.failure ?? "\(name) could not be explained"
    }

    /// Walks to a neighbour: it is explained, and -- when the picture does not
    /// hold it -- asked about, so its neighbourhood is drawn.
    public func walk(to name: String) async {
        if result?.nodes.contains(where: { $0.name == name }) != true {
            question = name
            await search()
        }
        await select(name)
    }

    /// The selection and its card closed -- and a clicked node's explain
    /// refusal with them (GUI 6h).
    public func clearSelection() {
        selected = nil
        explain = nil
        if refused != nil { dismissProblem() }
    }

    // MARK: - Building

    /// Re-parses the graph's sources where files changed (`graph update --
    /// <graph>`), or builds it again (`graph build -- <graph>`) when it has
    /// none -- supervised, then read again. The graph after `--` (GUI M21).
    public func rebuild() {
        guard let graph else { return }
        let sourced = !(stats?.sources.isEmpty ?? true)
        run(Argv.line(sourced ? ["graph", "update"] : ["graph", "build"], names: [graph]), saying: "What the rebuild said")
    }

    /// A collection graph's communities, detected and summarised by the
    /// utility model (`graph communities -- <graph>`), supervised.
    public func findCommunities() {
        guard let graph, stats?.isProse == true else { return }
        run(Argv.line(["graph", "communities"], names: [graph]), saying: "What finding communities said")
    }

    /// A new graph of a folder's code: `graph build --source <folder> --graph
    /// <name>`. The name goes as `--graph`'s value, "the same as NAME":
    /// `--source` is repeatable and would take a `--` after it as its own
    /// end (`Argv.endOfOptionsEaters`, GUI M21). A typed name, trimmed.
    public func build(name: String, folder: URL) {
        build(name: name, source: folder.path)
    }

    /// The same, from a folder's path as typed -- on a server, a path there
    /// (GUI 7c), since this Mac's open panel never names the server's files.
    public func build(name: String, source: String) {
        let name = name.trimmingCharacters(in: .whitespaces)
        let source = source.trimmingCharacters(in: .whitespaces)
        guard !name.isEmpty, !source.isEmpty else { return }
        graph = name
        run(Self.buildArguments(name: name, source: source), saying: "What the build said")
    }

    /// `graph build --source <folder> --graph <name>`: New graph's line, and
    /// what its sheet shows as typed (GUI M21).
    public static func buildArguments(name: String, folder: URL) -> [String] {
        buildArguments(name: name, source: folder.path)
    }

    public static func buildArguments(name: String, source: String) -> [String] {
        Argv.line(["graph", "build"], options: [.value("--source", source), .value("--graph", name)])
    }

    /// Runs `arguments` supervised, then reads again. What a run that
    /// succeeded said on stderr is kept under `title` for the graph it named
    /// -- before the read-back, which drops it should the read fall to
    /// another graph -- and starting drops the last run's (GUI M22).
    private func run(_ arguments: [String], saying title: String, finished: (@MainActor (JobProgress?) -> Void)? = nil) {
        guard let binary, let named = graph, job == nil else { return }
        doneNotes = nil
        building = JobProgress()
        let job = starter.startJob(binary: binary, arguments: arguments, streaming: false)
        self.job = job
        Task {
            for await update in job.updates { building?.apply(update) }
            self.job = nil
            let progress = building
            building = nil
            if let progress, progress.status == .done, !progress.notes.isEmpty {
                doneNotes = DoneNotes(graph: named, title: title, notes: progress.notes)
            }
            let dropped = await reread()
            if let finished {
                finished(progress)
            } else {
                switch progress?.status {
                case .done: say?(progress?.notices.last ?? "Built")
                case .failed(let message): failure = message
                default: break
                }
            }
            if let dropped { say?(dropped) }
        }
    }

    // MARK: - Export, report, dedupe, delete (GUI 4k)

    /// `graph export <format> --graph <graph> -o <file>`: the file the person
    /// picked in a save panel -- the CLI writes it, never to a default
    /// place -- its own sentence said. The format is the verb's subcommand.
    ///
    /// On a server the CLI writes to stdout (`-o -`) and the file is saved
    /// on this device (GUI 7c): the server's `-o` would write there.
    public func export(_ format: ExportFormat, to file: URL) async {
        guard let graph else { return }
        if reach.onServer {
            await fetch(
                Argv.line(format.command, options: [.value("--graph", graph), .value("-o", "-")]), doing: "Exporting", into: file,
                saying: "Exported graph \"\(graph)\" from the server to \(file.path)")
            return
        }
        await change(
            Argv.line(format.command, options: [.value("--graph", graph), .value("-o", file.path)]), doing: "Exporting")
    }

    /// `graph report --graph <graph> --out <file>`: the Markdown summary the
    /// CLI assembles from the store, written where the person picked.
    /// On a server the report is printed (no `--out`) and saved on this
    /// device (GUI 7c).
    public func saveReport(to file: URL) async {
        guard let graph else { return }
        if reach.onServer {
            await fetch(
                Argv.line(["graph", "report"], options: [.value("--graph", graph)]), doing: "Saving the report", into: file,
                saying: "Wrote the report on graph \"\(graph)\" from the server to \(file.path)")
            return
        }
        await change(Argv.line(["graph", "report"], options: [.value("--graph", graph), .value("--out", file.path)]), doing: "Saving the report")
    }

    /// The name a save panel offers for `format`: the CLI's own default file
    /// name, `<graph>.<ext>`.
    public func exportName(_ format: ExportFormat) -> String {
        "\(graph ?? "graph").\(format.fileExtension)"
    }

    /// The name a save panel offers for the report.
    public var reportName: String { "\(graph ?? "graph")-report.md" }

    /// A dedupe's dry run -- `graph dedupe --dry-run -- <graph>`, which changes
    /// nothing -- shown before anything merges: its document's plan on a
    /// binary that has one (the CLI's M31, the admin route's body byte for
    /// byte; GUI M15), else the text it prints, and the text too where the
    /// binary refuses the flag. `--dry-run` is always asked: without it the
    /// read would merge.
    public func planDedupe() async {
        guard let binary, let graph, job == nil else { return }
        dedupe = .planning
        let asks = ProseReads.asksDocuments(vocabulary: vocabulary())
        switch await runner.documentOrText(binary: binary, Self.dedupeArguments(graph, dryRun: true), asksDocument: asks, DedupePlan.init(document:)) {
        case .document(let plan): dedupe = .found(plan)
        case .text(let text): dedupe = .planned(text.trimmingCharacters(in: .newlines))
        case .failed(let why): dedupe = .failed(why)
        }
    }

    /// Whether the dry run named entities to merge: its plan's groups where
    /// the document states them, else a line the CLI starts `Would merge
    /// into` (`graph.cpp`'s dedupe); nothing is offered to merge where it
    /// found nothing.
    public var dedupeMerges: Bool {
        switch dedupe {
        case .found(let plan)?: plan.merges
        case .planned(let text)?: text.split(whereSeparator: \.isNewline).contains { $0.hasPrefix("Would merge into ") }
        default: false
        }
    }

    /// The merge the dry run showed, on the person's word: `graph dedupe --
    /// <graph>`, supervised, then read again, its lines kept on the sheet.
    public func confirmDedupe() {
        guard let graph, dedupeMerges else { return }
        dedupe = .merging
        run(Self.dedupeArguments(graph, dryRun: false), saying: "What the merge said") { [weak self] progress in
            guard let self else { return }
            switch progress?.status {
            case .done: dedupe = .merged(progress?.notices.joined(separator: "\n") ?? "")
            case .failed(let message): dedupe = .failed(message)
            default: dedupe = .failed("the merge was stopped")
            }
        }
    }

    /// `graph dedupe [--dry-run] -- <graph>`: the dry run's line or the
    /// merge's, and what the dedupe sheet shows as typed (GUI M21).
    public static func dedupeArguments(_ graph: String, dryRun: Bool) -> [String] {
        Argv.line(["graph", "dedupe"], options: dryRun ? [.flag("--dry-run")] : [], names: [graph])
    }

    public func dismissDedupe() {
        guard dedupe != .merging else { return }
        dedupe = nil
    }

    /// Asks before deleting the chosen graph.
    public func askToDelete() {
        pendingDelete = graph
    }

    /// `graph delete -- <graph>` once the person said yes to `name`, the graph
    /// the dialog showed -- a named graph's database removed, its config entry
    /// kept; a collection's graph cleared, its chunks kept -- read back, the
    /// CLI's own sentence said. The dialog's closing clears `pendingDelete`
    /// before its button's action runs, so the name is handed in (GUI M20);
    /// `pendingDelete` is cleared only while it is still `name`.
    public func confirmDelete(_ name: String) async {
        if pendingDelete == name { pendingDelete = nil }
        result = nil
        selected = nil
        explain = nil
        layout = GraphLayout(nodes: [], edges: [])
        await change(Self.deleteArguments(name), doing: "Deleting")
    }

    /// `graph delete -- <graph>`: the line a confirmed delete runs, and its
    /// dialog shows as typed (GUI M21).
    public static func deleteArguments(_ graph: String) -> [String] {
        Argv.line(["graph", "delete"], names: [graph])
    }

    /// Runs a command, reads again, and says the CLI's first line -- or its
    /// failure.
    private func change(_ arguments: [String], doing: String) async {
        guard let binary, working == nil else { return }
        working = doing
        let outcome = await runner.command(binary: binary, arguments)
        working = nil
        let dropped = await reread()
        if let failure = outcome.failure {
            dismissProblem()
            problem = failure
        } else if case .done(let stdout) = outcome {
            dismissProblem()
            say?(stdout.split(whereSeparator: \.isNewline).first.map(String.init) ?? "Done")
        }
        if let dropped { say?(dropped) }
    }

    /// A command whose stdout is the document, saved on this device -- an
    /// export or a report from a server (GUI 7c). A refusal is said in the
    /// CLI's words; a file this device could not write, in its own.
    private func fetch(_ arguments: [String], doing: String, into file: URL, saying: String) async {
        guard let binary, working == nil else { return }
        working = doing
        let outcome = await runner.command(binary: binary, arguments)
        working = nil
        if let failure = outcome.failure {
            dismissProblem()
            problem = failure
        } else if case .done(let stdout) = outcome {
            dismissProblem()
            do {
                try write(stdout, file)
                say?(saying)
            } catch {
                problem = "Could not save \(file.path) on this Mac: \(error.localizedDescription)"
            }
        }
    }

    /// The alert gone -- its OK, or another line taking its place. A clicked
    /// node's explain refusal takes that node's selection with it: the OK
    /// is that refusal's Clear (GUI 6h).
    public func dismissProblem() {
        if let refused, selected == refused {
            selected = nil
            explain = nil
        }
        problem = nil
        refused = nil
    }

    public var isBuilding: Bool { building != nil }

    /// The notes' card dismissed.
    public func dismissNotes() {
        doneNotes = nil
    }

    /// The edges to draw, between nodes the layout placed.
    public var edges: [GraphEdge] { result?.edges ?? [] }

    public var emptyText: String? {
        if let failure { return failure }
        if graph == nil { return "No code graph yet. Build one from a folder of code: no model, no key, no network." }
        if let stats, stats.isProse, !stats.built {
            return "\(stats.graph)'s graph isn't built yet. Building it has a model read every chunk for the things it names and how they relate."
        }
        if let stats, !stats.isProse, !stats.built {
            return "\(stats.graph) has no graph built. Rebuild parses its sources again -- no model, no key, no network."
        }
        if result == nil && report != nil { return nil }
        if result == nil { return "Search the graph: a function, a class, a file, or words naming some." }
        if result?.nodes.isEmpty == true { return "Nothing in \(graph ?? "the graph") matches “\(question)”." }
        return nil
    }
}
