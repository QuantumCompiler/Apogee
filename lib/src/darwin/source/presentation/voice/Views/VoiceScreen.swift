import AVFoundation
import BusinessJobs
import BusinessMedia
import BusinessReads
import PresentationShell
import PresentationStyles
import SwiftUI

/// The Voice place: the speeches, one played with its sentences followed,
/// and the say sheet.
public struct VoiceScreen: View {
    @Bindable private var model: VoiceViewModel
    @State private var addingFolder = false

    public init(model: VoiceViewModel) {
        self.model = model
    }

    public var body: some View {
        VStack(spacing: 0) {
            ScreenHeader(title: "Voice") {
                Button("Say something…") { model.sheetOpen = true }.disabled(model.isRunning)
            }
            Divider()
            HStack(spacing: 0) {
                VStack(spacing: 0) {
                    ScrollView {
                        LazyVStack(alignment: .leading, spacing: 1) {
                            if let install = model.installing {
                                installCard(install, of: model)
                            }
                            if let run = model.run {
                                HStack {
                                    Text(run.status == .running ? (run.segment.map { "Segment \($0.done) of \($0.of)" } ?? "Speaking") : Self.status(run))
                                        .font(.apogeeSmall)
                                    Spacer()
                                    if model.isRunning {
                                        Button("Stop") { Task { await model.stop() } }
                                    } else {
                                        Button("Dismiss") { model.dismissRun() }
                                    }
                                }
                                .padding(Spacing.m)
                                .background(Palette.card, in: RoundedRectangle(cornerRadius: Radius.card))
                            }
                            ForEach(model.speeches) { speech in
                                let current = model.selected == speech.output
                                Button {
                                    model.select(speech)
                                } label: {
                                    VStack(alignment: .leading, spacing: 2) {
                                        Text(speech.name).font(.apogeeBody).lineLimit(1)
                                        Text(([speech.voice] + [SpeechPage.length(speech).map { String(format: "%.1f s", $0) }].compactMap { $0 }).joined(separator: " · "))
                                            .font(.apogeeMeta)
                                            .foregroundStyle(Palette.textTertiary)
                                    }
                                    .padding(Spacing.m)
                                    .frame(maxWidth: .infinity, alignment: .leading)
                                    .background(current ? Palette.selection : .clear, in: RoundedRectangle(cornerRadius: Radius.row))
                                    .contentShape(Rectangle())
                                }
                                .buttonStyle(.plain)
                            }
                            if let note = model.serverNote {
                                NotOnServerNote(note.text)
                            } else if model.speeches.isEmpty && model.run == nil && model.installing == nil {
                                Text("No speeches yet. Text is spoken into a WAV, its record beside it in ~/Music/Apogee.")
                                    .font(.apogeeSmall)
                                    .foregroundStyle(Palette.textTertiary)
                                    .padding(Spacing.m)
                            }
                            ForEach(model.skipped, id: \.file) { skip in
                                Text("\((skip.file as NSString).lastPathComponent): \(skip.reason)")
                                    .font(.apogeeMeta)
                                    .foregroundStyle(Palette.textTertiary)
                                    .padding(.horizontal, Spacing.m)
                            }
                        }
                        .padding(Spacing.s)
                    }
                    Divider()
                    HStack {
                        Spacer()
                        // An added folder is this Mac's (GUI 7c).
                        if !model.reach.onServer {
                            Button("Add a folder…") { addingFolder = true }.font(.apogeeSmall)
                        }
                    }
                    .padding(Spacing.s)
                }
                .frame(width: 264)
                .background(Palette.sidebar)
                Divider()
                if let speech = model.selectedSpeech {
                    SpeechPage(model: model, speech: speech)
                } else {
                    EmptyState(symbol: "waveform", title: "Voice", message: "Pick a speech to hear it, its sentences followed as they are spoken.")
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
            }
        }
        .sheet(isPresented: $model.sheetOpen) { SaySheet(model: model) }
        .sheet(isPresented: Binding(get: { model.consent != nil }, set: { if !$0 && model.consent != nil { model.decline() } })) {
            if let consent = model.consent {
                InstallConsentSheet(
                    set: consent.set, said: consent.said, command: consent.command,
                    rebuild: consent.rebuilds ? MediaLibrary.rebuildNote : nil, install: model.install, decline: model.decline)
            }
        }
        .fileImporter(isPresented: $addingFolder, allowedContentTypes: [.folder]) { result in
            if case .success(let url) = result { model.add(folder: url) }
        }
    }

    static func status(_ run: JobProgress) -> String {
        switch run.status {
        case .done: "Done"
        case .stopped: "Stopped: nothing was written"
        case .failed(let message): message
        case .running: "Speaking"
        }
    }
}

/// The install the person said yes to, as styles' card draws one: its line
/// and Stop while it runs, how it ended and Dismiss after (GUI 4f).
@MainActor
func installCard(_ install: RuntimeInstall, of model: VoiceViewModel) -> some View {
    InstallCard(
        headline: install.headline, command: install.command, state: InstallCardState.of(install.phase), detail: install.detail,
        stop: { Task { await model.stop() } }, dismiss: model.dismissInstall)
}

/// An install's phase as the card draws it.
enum InstallCardState {
    static func of(_ phase: RuntimeInstall.Phase) -> InstallCard.State {
        switch phase {
        case .running: .running
        case .installed: .installed
        case .stopped: .stopped
        case .failed: .failed
        }
    }
}

/// One speech: the player, and its sentences lit as they are spoken.
struct SpeechPage: View {
    @Bindable var model: VoiceViewModel
    let speech: SpeechRecord

    /// How long the speech is: the record's own length, else where its last
    /// sentence ends.
    static func length(_ speech: SpeechRecord) -> Double? {
        speech.seconds ?? speech.sentences.last.map { $0.offset + $0.seconds }
    }

    /// What it was spoken on, where the record says (the CLI's 53m): `Spoken
    /// on MLX · mlx 0.31.2, mlx-audio 0.6.1`. A record from before there were
    /// two engines is drawn as it always was.
    static func engine(_ speech: SpeechRecord) -> String? {
        speech.recordedEngine.map { "Spoken on " + $0.said(versions: speech.versions) }
    }
    @State private var player: AVAudioPlayer?
    @State private var playing = false

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: Spacing.l) {
                HStack {
                    Button(playing ? "Pause" : "Play") { toggle() }
                        .keyboardShortcut(.space, modifiers: [])
                    Text(Self.length(speech).map { String(format: "%.1f of %.1f s", model.position, $0) } ?? String(format: "%.1f s", model.position))
                        .font(.apogeeMeta.monospacedDigit())
                        .foregroundStyle(Palette.textSecondary)
                    Spacer()
                    Text("\(speech.voice)\(speech.language.map { " · \($0)" } ?? "") · \(speech.model)")
                        .font(.apogeeMeta)
                        .foregroundStyle(Palette.textTertiary)
                }
                if let engine = Self.engine(speech) {
                    Text(engine).font(.apogeeMeta).foregroundStyle(Palette.textTertiary).textSelection(.enabled)
                }
                VStack(alignment: .leading, spacing: Spacing.s) {
                    ForEach(Array(speech.sentences.enumerated()), id: \.offset) { index, sentence in
                        Button {
                            seek(to: index)
                        } label: {
                            Text(sentence.text)
                                .font(.apogeeProse)
                                .foregroundStyle(model.currentSentence == index ? Palette.textPrimary : Palette.textSecondary)
                                .padding(.horizontal, Spacing.s)
                                .padding(.vertical, Spacing.xs)
                                .background(model.currentSentence == index ? Palette.selection : .clear, in: RoundedRectangle(cornerRadius: Radius.row))
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                        .buttonStyle(.plain)
                        .help(String(format: "from %.1f s", sentence.offset))
                    }
                }
                if !model.reach.onServer {
                    Button("Show in Finder") { NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: speech.output)]) }
                }
            }
            .padding(Spacing.xl)
            .frame(maxWidth: Layout.mediaContentMax, alignment: .leading)
            .frame(maxWidth: .infinity)
        }
        .task(id: speech.output) {
            player = try? AVAudioPlayer(contentsOf: URL(fileURLWithPath: speech.output))
            playing = false
            // The clock the highlight follows: the player's own position.
            while !Task.isCancelled {
                if let player { model.position = player.currentTime }
                if playing, player?.isPlaying == false { playing = false }
                try? await Task.sleep(for: .milliseconds(50))
            }
        }
        .onDisappear { player?.stop() }
    }

    private func toggle() {
        guard let player else { return }
        if player.isPlaying {
            player.pause()
            playing = false
        } else {
            player.play()
            playing = true
        }
    }

    private func seek(to sentence: Int) {
        guard let player, let start = model.start(of: sentence) else { return }
        player.currentTime = start
        model.position = start
        if !player.isPlaying {
            player.play()
            playing = true
        }
    }
}

/// The say sheet: the text, a voice from the model's own, the speed.
struct SaySheet: View {
    @Bindable var model: VoiceViewModel

    var body: some View {
        VStack(alignment: .leading, spacing: Spacing.m) {
            Text("Say something").font(.apogeeHeading)
            TextField("What to say", text: $model.text, axis: .vertical).lineLimit(3...8)
            if model.models.count > 1 {
                // More than one voice model: the CLI asks which rather than
                // guess (its 53m), so the sheet names the one picked.
                Picker("Voice model", selection: Binding(get: { model.voiceModel ?? "" }, set: { handle in Task { await model.choose(model: handle) } })) {
                    ForEach(model.models) { voiceModel in
                        Text(model.label(voiceModel)).tag(voiceModel.handle)
                    }
                }
            }
            if model.voices.isEmpty {
                Text(model.voiceModel == nil
                    ? "No voice model is in the store yet: apogee models pull hexgrad/Kokoro-82M brings one."
                    : "The voice model lists no voices.")
                    .font(.apogeeSmall)
                    .foregroundStyle(Palette.textSecondary)
            } else {
                Picker("Voice", selection: $model.voice) {
                    Text("The default (af_heart when it has it)").tag("")
                    ForEach(model.voices) { group in
                        Section(group.language) {
                            ForEach(group.voices, id: \.self) { Text($0).tag($0) }
                        }
                    }
                }
            }
            HStack {
                Text("Speed")
                Slider(value: $model.speed, in: 0.5...2.0, step: 0.1)
                Text(String(format: "%.1f×", model.speed)).font(.apogeeMeta.monospacedDigit())
            }
            if let line = model.engineLine {
                Label(line, systemImage: "cpu")
                    .font(.apogeeSmall)
                    .foregroundStyle(Palette.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Text(model.reach.onServer ? "Written on the server as \(model.plannedOutputPath) -- never over a file that is there." : "Written to \(model.plannedOutput.path) -- never over a file that is there.")
                .font(.apogeeSmall)
                .foregroundStyle(Palette.textSecondary)
            if let arguments = model.plannedArguments {
                Text("apogee " + Argv.shown(arguments)).font(.apogeeCode).foregroundStyle(Palette.textTertiary).textSelection(.enabled)
            }
            HStack {
                Spacer()
                Button("Cancel", role: .cancel) { model.sheetOpen = false }.keyboardShortcut(.cancelAction)
                Button("Speak") { model.speak() }
                    .keyboardShortcut(.return, modifiers: .command)
                    .disabled(model.plannedArguments == nil || model.isInstalling)
            }
        }
        .padding(Spacing.xl)
        .frame(width: 560)
    }
}

#if DEBUG
#Preview("A speech, its second sentence lit") {
    let model = VoicePreview.speeches("screen-read")
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await VoicePreview.playing(model, at: 1.2) }
}

#Preview("On a server: the speeches not listed, say still there") {
    let model = VoicePreview.speeches("screen-server", spoken: false)
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task {
            model.serverVersion = { "0.2.4" }
            await model.connect(binary: URL(string: "apogee-server://studio")!)
        }
}

#Preview("No speeches yet") {
    let model = VoicePreview.speeches("screen-empty", spoken: false)
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await model.connect(binary: previewBinary) }
}

#Preview("A record whose speech is gone, passed over and said") {
    let model = VoicePreview.speechGone("screen-gone")
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await model.connect(binary: previewBinary) }
}

#Preview("Speaking: segment 1 of 2") {
    let model = VoicePreview.speeches("screen-running", starter: PreviewJobs(said: VoicePreview.segment))
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await VoicePreview.say(model) }
}

#Preview("Refused for its runtime: asking to install") {
    let model = VoicePreview.speeches("screen-refused", starter: VoicePreview.runs([VoicePreview.refusedRun]))
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await VoicePreview.say(model) }
}

#Preview("Refused for its runtime, said in the stream's error: asking to install") {
    let model = VoicePreview.speeches("screen-refused-said", starter: VoicePreview.runs([VoicePreview.refusedRunSaid]))
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await VoicePreview.say(model) }
}

#Preview("Not installed: the refusal stands") {
    let model = VoicePreview.speeches("screen-declined", starter: VoicePreview.runs([VoicePreview.refusedRun]))
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task {
            await VoicePreview.say(model)
            await VoicePreview.until { model.consent != nil }
            model.decline()
        }
}

#Preview("Installing the voice set, Stop beside it") {
    let model = VoicePreview.speeches("install-running", starter: VoicePreview.runs([VoicePreview.refusedRun, VoicePreview.installRunning]))
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await VoicePreview.install(model) }
}

#Preview("The install failed, in the CLI's words") {
    let model = VoicePreview.speeches("install-failed", starter: VoicePreview.runs([VoicePreview.refusedRun, VoicePreview.installFailed]))
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await VoicePreview.install(model) }
}

#Preview("Installed, the refused speech spoken again") {
    let model = VoicePreview.speeches("install-done", starter: VoicePreview.runs([VoicePreview.refusedRun, VoicePreview.installDone]))
    VoiceScreen(model: model)
        .frame(width: 1100, height: 600)
        .task { await VoicePreview.install(model) }
}

#Preview("Hello there: its first sentence lit") {
    let model = VoicePreview.speeches("page-first")
    if let speech = VoicePreview.spoken(by: model) {
        SpeechPage(model: model, speech: speech)
            .frame(width: 800, height: 420)
            .task { await VoicePreview.playing(model, at: 0) }
    }
}

#Preview("Its second sentence lit") {
    let model = VoicePreview.speeches("page-second")
    if let speech = VoicePreview.spoken(by: model) {
        SpeechPage(model: model, speech: speech)
            .frame(width: 800, height: 420)
            .task { await VoicePreview.playing(model, at: 1.2) }
    }
}

#Preview("Say something, in the model's own voices") {
    let model = VoicePreview.speeches("sheet-voices")
    SaySheet(model: model)
        .task {
            await model.connect(binary: previewBinary)
            model.text = "Hello there. How are you?"
            model.voice = "bf_emma"
        }
}

#Preview("Say something: Kokoro beside its MLX build, PyTorch first") {
    let model = VoicePreview.speeches("sheet-two", spoken: false, runner: VoicePreview.engines)
    SaySheet(model: model)
        .task {
            await model.connect(binary: previewBinary)
            model.text = "Hello there. How are you?"
        }
}

#Preview("Say something: its MLX build picked, --engine mlx") {
    let model = VoicePreview.speeches("sheet-two-mlx", spoken: false, runner: VoicePreview.engines)
    SaySheet(model: model)
        .task {
            await model.connect(binary: previewBinary)
            await model.choose(model: VoicePreview.voiceMLX)
            model.text = "Hello there. How are you?"
            model.voice = "bf_emma"
        }
}

#Preview("A speech spoken on MLX") {
    let model = VoicePreview.spokenOnEach("page-mlx")
    if let speech = VoicePreview.speech("hello-mlx.wav", of: model) {
        SpeechPage(model: model, speech: speech)
            .frame(width: 800, height: 420)
            .task {
                await model.connect(binary: previewBinary)
                model.select(speech)
            }
    }
}

#Preview("A speech spoken on PyTorch, its engine recorded") {
    let model = VoicePreview.spokenOnEach("page-torch")
    if let speech = VoicePreview.speech("hello-pytorch.wav", of: model) {
        SpeechPage(model: model, speech: speech)
            .frame(width: 800, height: 420)
            .task {
                await model.connect(binary: previewBinary)
                model.select(speech)
            }
    }
}

#Preview("Say something, no voice model in the store") {
    let model = VoicePreview.speeches("sheet-no-model", runner: VoicePreview.noVoiceModel)
    SaySheet(model: model)
        .task {
            await model.connect(binary: previewBinary)
            model.text = "Hello there. How are you?"
        }
}
#endif
