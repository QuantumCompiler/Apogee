import BusinessJobs
import BusinessMedia
import BusinessReads
import DataProtocol
import Foundation
import InfrastructureProcess
import Observation

/// Compositions: a brief made into a narrated video, scene by scene, stopped
/// and resumed truthfully, and edited by instruction with its diff.
///
/// SwiftUI-free (ADR 0002). The project document is the progress: while a
/// composition renders, the screen re-reads the document the composer saves
/// after every step -- never an accounting of its own. Every run is the
/// person's command; stopping keeps the finished scenes, and the same command
/// again renders only what the project lacks.
///
/// Since GUI 4f every refusal has its door here, as on its siblings': the
/// voice model is named where the store holds two or more, and a runtime
/// not installed is asked about and installed under supervision, then the
/// refused composition run again. A plan says it was planned. The edit's
/// preview is a run of the place's -- Stop reaches it, a time limit bounds
/// it, nothing renders beside it. The scan's passed-over projects are
/// listed, and the sheet says before the run whether the captions burn in.
///
/// Since GUI 6j the preview is said for what it is: the CLI's edit dry run
/// writes nothing (its 52c), so Render runs the command again and its
/// planner plans the edit again. The sheet says so beside Render, a preview
/// planned for other arguments is dropped, and an edit's page says when the
/// render's own plan came out otherwise than the preview drawn beside it.
@MainActor
@Observable
public final class ComposeViewModel {
    /// What the sheet is doing.
    public enum Sheet: Equatable, Sendable {
        case new
        case edit(ProjectRecord)
    }

    public private(set) var projects: [ProjectRecord] = []
    /// The documents the scan passed over, and why: not JSON, or a project
    /// whose video is not where it says -- listed as Clips and Voice list
    /// theirs.
    public private(set) var skipped: [MediaLibrary.Skipped] = []
    public private(set) var selected: String?
    public var sheet: Sheet?
    /// The sheet's form; a change that alters the command Render would run
    /// drops the preview planned for the earlier one (GUI 6j).
    public var form = ComposeForm() {
        didSet { dropStalePreview() }
    }
    /// The edit's preview: the edited project a dry run printed, and its diff
    /// -- only while the form still makes the command it was planned for.
    public private(set) var preview: ProjectRecord?
    /// How long the edit's dry run is given before it is stopped: one
    /// planning call, a planner that never answers bounded and said.
    public let previewLimit: Duration
    /// The run going now (its output), its progress.
    public private(set) var running: String?
    public private(set) var run: JobProgress?
    public private(set) var failure: String?
    public var say: (@MainActor (String) -> Void)?
    /// Whether the build streams a run's events (52b), and whether it plans a
    /// new brief alone (52c's dry run) -- the last session's announcement.
    public var streams: @MainActor () -> Bool = { false }
    public var plansAlone: @MainActor () -> Bool = { false }
    /// The library's folders: where compositions are written, and read.
    public var folders: @MainActor () -> [URL] = { [] }
    /// Reads the store's voice models and `check`: the composition's runner.
    public var reader: (any CommandRunning)?

    /// The store's voice models, read as the say sheet reads them, in the
    /// order it offers them (PyTorch first); the new sheet names one -- with
    /// `--voice-model` -- only where there are two or more, which the CLI
    /// refuses to choose between (the Voice place's rule).
    public private(set) var voiceModels: [MediaModel] = []
    /// The voice model picked, by its store handle.
    public private(set) var voiceModel: String?
    /// Whether this machine's ffmpeg burns the captions in, as `check` says;
    /// `nil` before `check` has answered, or where it has no such row.
    public private(set) var captions: CaptionsAbility?
    /// Whether `check` has answered since the sheet opened.
    public private(set) var checkRead = false

    /// The install a refused composition named, waiting on the person's yes.
    public private(set) var consent: InstallConsent?
    /// The install the person said yes to, as it runs and, ended, until
    /// dismissed: what the list draws as its card.
    public private(set) var installing: RuntimeInstall?
    /// The install another place runs now, as the children registry labels
    /// it (`apogee train setup`, `apogee bootstrap`), or `nil`: a second
    /// `train setup` into the one environment is never offered beside it
    /// (4f), nor started -- from a consent raised earlier, or a rebuild
    /// offer -- while it runs (6c).
    public var installElsewhere: @MainActor () -> String? = { nil }
    /// A run on the environment's Python another place runs now -- a clip,
    /// a composition, a speech, training -- as the registry labels it, or
    /// `nil`: a rebuild, which moves the environment aside, waits for it
    /// (GUI 6c).
    public var usingEnvironment: @MainActor () -> String? = { nil }

    private let starter: any JobStarting
    private let pollInterval: Duration
    private var binary: URL?
    private var job: (any JobRunning)?
    private var previewJob: (any JobRunning)?
    private var previewTimedOut = false
    private var installJob: (any JobRunning)?
    /// The arguments of each composition's last run, to resume it exactly.
    private var commands: [String: [String]] = [:]
    /// The command the drawn preview was planned for: Render's own, without
    /// the dry run (GUI 6j).
    private var previewedArguments: [String]?
    /// Each edit rendered from the preview drawn beside its Render, by its
    /// output: that preview, kept in memory for this run of the app alone --
    /// never written -- so the page can say where the render's own plan came
    /// out otherwise (GUI 6j).
    private var previewedRenders: [String: ProjectRecord] = [:]

    /// A refused composition, run again once its install is in -- and only then.
    private struct Retry {
        let arguments: [String]
        let output: String
        let resumable: [String]
    }

    private var retryAfterInstall: Retry?

    /// The server's `apogee` version, for the media note (GUI 7c).
    public var serverVersion: @MainActor () -> String? = { nil }
    /// The clock a server's output name is stamped by.
    public var now: @MainActor () -> Date = { Date() }

    /// Where the place's runs go (GUI 7c): this Mac, or the server.
    public var reach: Reach { Reach(binary: binary) }

    /// What the compositions say on a server (GUI 7c): the server lists no
    /// projects yet -- compose still runs there. `nil` on this Mac.
    public var serverNote: NotOnServer? {
        reach.onServer ? NotOnServer(reason: NotOnServer.mediaList, version: serverVersion()) : nil
    }

    public init(starter: any JobStarting, pollInterval: Duration = .seconds(1), previewLimit: Duration = .seconds(300)) {
        self.starter = starter
        self.pollInterval = pollInterval
        self.previewLimit = previewLimit
    }

    public func connect(binary: URL?) {
        self.binary = binary
        refresh()
    }

    public func appeared() {
        refresh()
    }

    /// The projects, read again from the folders, and those passed over.
    public func refresh() {
        // A server's projects are the server's: nothing of this Mac's
        // folders stands for them (GUI 7c).
        guard !reach.onServer else {
            projects = []
            skipped = []
            return
        }
        let scan = MediaLibrary.projects(in: folders())
        projects = scan.records
        skipped = scan.skipped
    }

    /// What the new sheet needs of the store: its voice models (`models
    /// list`) and whether its ffmpeg burns captions (`check`'s `ffmpeg
    /// captions` row, the CLI's 52e). Read each time the sheet opens -- and
    /// only then, so no `check` runs for a place merely shown.
    public func readStore() async {
        guard let reader, let binary else { return }
        if let read = await MediaModel.readVoiceModels(reader, binary: binary) {
            voiceModels = read
            if voiceModel == nil || !read.contains(where: { $0.handle == voiceModel }) { voiceModel = read.first?.handle }
        }
        if let document = await reader.report(binary: binary, ["check"]).document {
            captions = CaptionsAbility(check: document.value)
            checkRead = true
        }
    }

    public func select(_ project: ProjectRecord) {
        selected = project.output
    }

    public var selectedProject: ProjectRecord? {
        selected.flatMap { s in projects.first { $0.output == s } }
    }

    /// The project an edit came from, when it is in the library.
    public func parent(of project: ProjectRecord) -> ProjectRecord? {
        project.parent.flatMap { p in projects.first { $0.output == p || $0.output + ".json" == p } }
    }

    // MARK: - Making

    private var outputFolder: URL? { folders().first }

    public func newComposition() {
        form = ComposeForm()
        preview = nil
        previewedArguments = nil
        sheet = .new
        Task { await readStore() }
    }

    /// Picks the voice model the composition narrates with, by its handle.
    public func choose(voiceModel handle: String) {
        guard voiceModels.contains(where: { $0.handle == handle }) else { return }
        voiceModel = handle
    }

    /// How the picker names a voice model among the store's.
    public func label(_ model: MediaModel) -> String { model.label(among: voiceModels) }

    /// Whether the new sheet names a voice model: the store holds two or more.
    public var namesVoiceModel: Bool { voiceModels.count > 1 }

    /// Where the sheet's composition is written: a free name in the first
    /// folder -- free of an `.srt` too while it has captions, which the
    /// composer keeps beside the video and never writes over (the CLI's 55c).
    public var plannedOutput: URL? {
        guard !reach.onServer, let folder = outputFolder else { return nil }
        return MediaLibrary.freePath(in: folder, base: plannedBase, ext: "mp4", besides: form.captions ? ["srt"] : [])
    }

    private var plannedBase: String {
        switch sheet {
        case .edit(let project):
            (project.name as NSString).deletingPathExtension + "-edit"
        default:
            MediaLibrary.stem(form.brief).isEmpty ? "composition" : MediaLibrary.stem(form.brief)
        }
    }

    /// The output the sheet's command names: a free name in the first
    /// folder here, a bare name the server reads in its own folder there
    /// (GUI 7c).
    public var plannedOutputPath: String? {
        reach.onServer ? MediaLibrary.serverName(base: plannedBase, ext: "mp4", at: now()) : plannedOutput?.path
    }

    public var plannedArguments: [String]? {
        plannedOutputPath.flatMap { formed.arguments(output: $0) }
    }

    /// The form as it runs: the voice model picked, where one is named.
    private var formed: ComposeForm {
        var form = form
        if namesVoiceModel, let voiceModel { form.voiceModel = voiceModel }
        return form
    }

    /// What the new sheet says of the captions before the run, from
    /// `check`'s row: burned in, or kept beside the video as an `.srt` -- the
    /// CLI decides, the sheet says it. `nil` with captions off, or before
    /// `check` has answered.
    public var captionsLine: String? {
        guard form.captions, checkRead else { return nil }
        guard let captions else {
            return "This apogee's check doesn't say whether its ffmpeg burns captions in: the composition's page says once it renders."
        }
        if captions.burns { return "Captions will be burned into the frames: this ffmpeg has libass." }
        let srt = plannedOutputPath.map { (($0 as NSString).lastPathComponent as NSString).deletingPathExtension + ".srt" } ?? "an .srt"
        return "Captions will be kept beside the video as \(srt), not burned in: \(captions.reason)."
    }

    /// What brings the ability, in `check`'s words, while the captions would
    /// be kept rather than burned in.
    public var captionsRemedy: String? {
        guard form.captions, let captions, !captions.burns else { return nil }
        return captions.remedy
    }

    /// Whether the place runs something now: a composition, the edit's
    /// preview, or the install one needs.
    public var isRunning: Bool { job != nil || previewJob != nil || installJob != nil }

    /// Whether the install the person said yes to runs now.
    public var isInstalling: Bool { installJob != nil }

    /// Whether the edit's preview -- its dry run -- runs now.
    public var previewing: Bool { previewJob != nil }

    /// Composes the sheet's brief: planned and rendered in one run with
    /// Stop -- or, where the build plans alone (52c), planned first and shown,
    /// then rendered by the same command.
    public func compose(planFirst: Bool = false) {
        guard let arguments = plannedArguments, let output = plannedOutputPath else { return }
        guard !waitsForTheInstall() else { return }
        if !reach.onServer, let folder = outputFolder { try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true) }
        sheet = nil
        previewedRenders[output] = nil
        start(planFirst && plansAlone() ? Argv.adding(["--dry-run"], to: arguments) : arguments, output: output, resumable: arguments)
    }

    /// Renders a planned composition, or resumes a stopped one: its last
    /// command again, which renders only what the project lacks.
    public func resume(_ project: ProjectRecord) {
        guard !waitsForTheInstall() else { return }
        let arguments = commands[project.output] ?? Self.resumeArguments(project)
        start(arguments, output: project.output, resumable: arguments)
    }

    /// For a project whose command the app did not run: its brief and output
    /// -- the composer reads the rest from the project it keeps. The brief
    /// after `--`, as a new composition's (`Argv`).
    static func resumeArguments(_ project: ProjectRecord) -> [String] {
        Argv.line(["video", "compose"], options: [.value("-o", project.output)], names: [project.brief])
    }

    /// Whether an install runs, said: nothing composes beside it.
    private func waitsForTheInstall() -> Bool {
        guard let installing, isInstalling else { return false }
        say?("Installing first: compose once \(installing.command) has finished")
        return true
    }

    private func start(_ arguments: [String], output: String, resumable: [String]) {
        guard let binary, job == nil, previewJob == nil, installJob == nil else { return }
        let streaming = streams()
        // A brief may read like a flag; only an option plans.
        let planning = Argv.options(of: arguments).contains("--dry-run")
        let full = streaming ? Argv.adding(["--output-format", "stream-json"], to: arguments) : arguments
        commands[output] = resumable
        running = output
        selected = output
        run = JobProgress()
        failure = nil
        let job = starter.startJob(binary: binary, arguments: full, streaming: streaming)
        self.job = job
        Task {
            for await update in job.updates { run?.apply(update) }
            self.job = nil
            running = nil
            refresh()
            let name = (output as NSString).lastPathComponent
            switch run?.status {
            case .done:
                // A dry run plans on paper: its project is planned, never
                // composed, and Render it on its page renders the plan.
                say?(planning ? "Planned \(name): nothing is rendered yet -- Render it, on its page, renders the plan" : "Composed \(name)" + (reach.onServer ? " on the server" : ""))
            case .stopped:
                say?(planning ? "Stopped: nothing was planned" : "Stopped: the finished scenes are kept")
            case .failed(let message):
                refused(message, Retry(arguments: arguments, output: output, resumable: resumable))
            default:
                break
            }
        }
        // The project document is the progress: read it as the composer
        // saves it -- on this Mac; a server's is the server's, its run's
        // events the progress (GUI 7c).
        guard !reach.onServer else { return }
        Task {
            while self.running == output {
                if let project = ProjectRecord.beside(output) {
                    if let index = projects.firstIndex(where: { $0.output == output }) {
                        projects[index] = project
                    } else {
                        projects.insert(project, at: 0)
                    }
                }
                try? await Task.sleep(for: pollInterval)
            }
        }
    }

    /// A failed run: a runtime not installed -- named in the stream's error
    /// since the CLI's M29, on stderr alone before it -- is asked about, never
    /// assumed; anything else is the alert, in the CLI's words.
    private func refused(_ message: String, _ retry: Retry) {
        guard let asked = InstallConsent(error: run?.error, failure: message, stderr: run?.stderr ?? "") else {
            failure = message
            return
        }
        if let running = installElsewhere() {
            say?("\(running) is already running: compose again once it has finished")
        } else {
            consent = asked
            retryAfterInstall = retry
        }
    }

    /// Stops what runs as Ctrl-C does: a composition -- every finished scene
    /// stays -- the edit's preview, or the install, which then runs nothing
    /// again.
    public func stop() async {
        if let job {
            await job.stop(grace: .seconds(10))
        } else if let previewJob {
            await previewJob.stop(grace: .seconds(10))
        } else {
            await installJob?.stop(grace: .seconds(10))
        }
    }

    // MARK: - Consent and the install

    /// The person said yes: the install, supervised -- its card, Stop -- and
    /// once it is in, the refused composition run again; refused then for
    /// the other runtime, it is asked about in turn. A failed or stopped
    /// install is said, and runs nothing again. While another place installs
    /// -- or, for a rebuild, runs on the environment's Python -- it starts
    /// nothing: what runs is said and the consent kept, so Install works
    /// once it has finished (GUI 6c).
    public func install() {
        guard let consent, let binary, !isRunning else { return }
        if let waits = consent.waits(installing: installElsewhere(), usingEnvironment: usingEnvironment()) {
            say?(waits)
            return
        }
        self.consent = nil
        let retry = retryAfterInstall
        retryAfterInstall = nil
        installing = RuntimeInstall(arguments: consent.arguments)
        let job = starter.startJob(binary: binary, arguments: consent.arguments, streaming: false)
        installJob = job
        Task {
            // Its own fold, drawn as it moves: what it ends as is acted on
            // even when its card was put away the moment its end was said.
            var installing = RuntimeInstall(arguments: consent.arguments)
            for await update in job.updates {
                installing.apply(update)
                self.installing = installing
            }
            installJob = nil
            switch installing.phase {
            case .installed:
                say?("Installed: \(installing.command)" + (retry == nil ? "" : " -- composing again"))
                if let retry { start(retry.arguments, output: retry.output, resumable: retry.resumable) }
            case .failed:
                // An install its environment's Python cannot take names the
                // rebuild that can (the CLI's M19): asked next, the refused
                // composition kept to follow it -- only while nothing else
                // installs; otherwise its command is said, and the failure
                // stays on the card (GUI 6c).
                if let next = InstallConsent(afterFailed: consent.arguments, failure: installing.failure, stderr: installing.progress.stderr) {
                    if let running = installElsewhere() {
                        say?(next.heldBack(by: running))
                    } else {
                        self.installing = nil
                        self.consent = next
                        retryAfterInstall = retry
                    }
                } else {
                    say?("Not installed: \(installing.failure ?? installing.command)")
                }
            case .stopped:
                say?("The install was stopped before it finished: \(installing.command) runs it again")
            case .running:
                break
            }
        }
    }

    /// The person said no: nothing is installed, and the composition stays
    /// refused.
    public func decline() {
        let command = consent?.command ?? "apogee train setup"
        consent = nil
        retryAfterInstall = nil
        say?("Not installed. \(command) installs it whenever you want it")
    }

    /// The ended install's card, put away -- once its own end is said; a
    /// running one stays.
    public func dismissInstall() {
        guard installing?.phase != .running else { return }
        installing = nil
    }

    // MARK: - Editing

    public func edit(_ project: ProjectRecord) {
        form = ComposeForm()
        form.from = project.output
        preview = nil
        previewedArguments = nil
        sheet = .edit(project)
    }

    /// The edit planned on paper: `--dry-run`, its project printed as JSON --
    /// the diff from its own comparison (52c), or the documents compared.
    /// A run of the place's: never beside a composition or an install, Stop
    /// reaches it, and a planner that has not answered within `previewLimit`
    /// is stopped and said. A plan that lands once its edit's sheet has
    /// closed is dropped unsaid; one for words changed meanwhile, said.
    public func previewEdit() async {
        let output = plannedOutputPath ?? ""
        guard let binary, !isRunning, let arguments = form.arguments(output: output, dryRun: true) else { return }
        // What Render would run for this form: the preview is its plan, and
        // stands only while the form still makes it.
        let renders = form.arguments(output: output)
        // The edit it plans: it lands only on that edit's sheet.
        let from = form.from
        let job = starter.startJob(binary: binary, arguments: Argv.adding(["--output-format", "json"], to: arguments), streaming: false)
        previewJob = job
        previewTimedOut = false
        failure = nil
        let limit = previewLimit
        let timer = Task { [weak self] in
            try? await Task.sleep(for: limit)
            guard !Task.isCancelled, let self else { return }
            self.previewTimedOut = true
            await job.stop(grace: .seconds(10))
        }
        var lines: [String] = []
        var end: JobEnd?
        for await update in job.updates {
            switch update {
            case .said(let line): lines.append(line)
            case .ended(let ended): end = ended
            default: break
            }
        }
        timer.cancel()
        previewJob = nil
        if previewTimedOut {
            preview = nil
            failure = "The planner didn't answer within \(Self.said(limit)), so the preview was stopped: nothing was changed."
            return
        }
        if end?.interrupted == true {
            say?("Preview stopped: nothing was changed")
            return
        }
        if let value = JSONValue.parse(lines.joined(separator: "\n")), let project = ProjectRecord(value) {
            // Its sheet closed while it planned -- Cancel, Esc, or another
            // sheet opened: nothing changed, the person put the edit away, so
            // the plan is dropped unsaid (GUI 6j).
            guard case .edit = sheet, form.from == from else {
                preview = nil
                previewedArguments = nil
                return
            }
            preview = project
            previewedArguments = renders
            failure = nil
            // Typed into while it planned: the plan is the earlier words'.
            dropStalePreview()
            if preview == nil { say?("The edit changed while it was planned: preview the changes again") }
        } else {
            preview = nil
            failure = end?.stderrTail.lastLine ?? "the edit could not be planned"
        }
    }

    /// A time limit as the sheet says it: `5 minutes`, `90 seconds`.
    static func said(_ limit: Duration) -> String {
        let (seconds, attoseconds) = limit.components
        if attoseconds == 0, seconds >= 60, seconds % 60 == 0 {
            return seconds == 60 ? "1 minute" : "\(seconds / 60) minutes"
        }
        let value = Double(seconds) + Double(attoseconds) / 1e18
        return value == 1 ? "1 second" : "\(value.rounded() == value ? String(Int(value)) : String(value)) seconds"
    }

    /// The preview's diff against the project it edits -- only while the
    /// form still makes the command it was planned for (GUI 6j).
    public var previewDiff: (changes: [SceneChange], compared: Bool)? {
        guard let preview, previewStands, case .edit(let parent) = sheet else { return nil }
        return MediaLibrary.diff(edited: preview, parent: parent)
    }

    /// Whether the drawn preview is the plan of the command Render would run
    /// now: the same instruction, the same re-rolls, the same output.
    private var previewStands: Bool {
        guard let previewedArguments, let output = plannedOutputPath else { return false }
        return form.arguments(output: output) == previewedArguments
    }

    /// A preview planned for other arguments, dropped: the sheet offers
    /// Preview the changes again and draws no diff beside Render (GUI 6j).
    private func dropStalePreview() {
        guard preview != nil, !previewStands else { return }
        preview = nil
        previewedArguments = nil
    }

    /// Whether Render's run calls the planner: an edit with an instruction.
    /// A re-roll alone keeps the scenes as they are, so the CLI plans
    /// nothing for it (`video_compose.cpp`: the planner only for `--edit`).
    private var plansAgain: Bool { !form.instruction.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }

    /// What the edit sheet says under the drawn preview, beside Render (GUI
    /// 6j): the CLI's edit dry run writes nothing (its 52c), so Render runs
    /// the command again and plans the edit again -- with the planner the
    /// preview's `plan.backend` names, where its document names one. `nil`
    /// with no preview standing, and for a re-roll alone, which plans nothing.
    public var renderPlansAgain: String? {
        guard previewDiff != nil, let preview, plansAgain else { return nil }
        guard let planner = preview.planner else {
            return "Render plans the edit again: what renders can differ from this preview."
        }
        return "Render plans the edit again with \(planner): what renders can differ from this preview, and the planner is called a second time."
    }

    /// Render's help: what its run does, in brief (GUI 6j).
    public var renderHelp: String {
        guard plansAgain else { return "Renders the scenes chosen again on fresh seeds; nothing is planned" }
        guard previewDiff != nil, let preview else { return "Plans the edit and renders it, in one run" }
        return "Plans the edit again" + (preview.planner.map { " with \($0)" } ?? "") + ", then renders it: it can differ from this preview"
    }

    /// Renders the edit: the same command, without the dry run -- never
    /// beside its preview. A render with an instruction plans the edit again;
    /// the preview drawn beside it is kept for the page, in memory alone.
    public func renderEdit() {
        guard !isRunning, let output = plannedOutputPath, let arguments = form.arguments(output: output) else { return }
        previewedRenders[output] = plansAgain && previewStands ? preview : nil
        sheet = nil
        preview = nil
        previewedArguments = nil
        start(arguments, output: output, resumable: arguments)
    }

    /// What an edit's page says above its diff when the app rendered it from
    /// the preview drawn beside Render and the render's own plan changed the
    /// project otherwise (GUI 6j): per scene in order, its source, change
    /// words and narration, and the scenes left out -- never the seeds. `nil`
    /// when they match, and for a project the app did not render from a
    /// preview in this run.
    public func renderDiffers(_ project: ProjectRecord) -> String? {
        guard let previewed = previewedRenders[project.output], !MediaLibrary.sameChanges(project, as: previewed) else { return nil }
        return "The render planned again, and its changes differ from the preview"
    }

    /// A project's diff against the one it was edited from.
    public func diff(_ project: ProjectRecord) -> (changes: [SceneChange], compared: Bool)? {
        guard project.parent != nil else { return nil }
        return MediaLibrary.diff(edited: project, parent: parent(of: project))
    }

    public func dismissFailure() {
        failure = nil
    }
}
