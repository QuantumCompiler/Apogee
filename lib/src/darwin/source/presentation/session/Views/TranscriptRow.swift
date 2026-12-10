import DataProtocol
import PresentationStyles
import SwiftUI

/// One row of the conversation, drawn for what it is.
struct TranscriptRow: View {
    let item: TranscriptItem
    let model: SessionViewModel

    var body: some View {
        switch item.content {
        case .user(let text):
            VStack(alignment: .leading, spacing: Spacing.xs) {
                CardLabel(text: "You")
                Text(text)
                    .font(.apogeeProse)
                    .foregroundStyle(Palette.textPrimary)
                    .textSelection(.enabled)
            }
            .padding(Spacing.m)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Palette.control, in: RoundedRectangle(cornerRadius: Radius.card))
        case .activity(let activity):
            ActivityView(activity: activity)
        case .answer(let answer):
            VStack(alignment: .leading, spacing: Spacing.xs) {
                // The model's markdown drawn, live and read back alike; the
                // edge of one still streaming read tolerantly.
                if !answer.text.isEmpty || answer.tools == nil {
                    MarkdownText(answer.text, streaming: !answer.finished)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                if let tools = answer.toolsLine {
                    // What the turn's tools did, as the CLI counted them
                    // (APG-34): an answer claiming edits no tool made reads
                    // beside "No tools ran this turn".
                    Label(tools.text, systemImage: tools.noneRan ? "wrench.and.screwdriver" : "hammer")
                        .font(.apogeeMeta)
                        .foregroundStyle(tools.noneRan ? Palette.warning : Palette.textSecondary)
                        .textSelection(.enabled)
                        .help(tools.detail.isEmpty ? tools.text : tools.detail)
                }
                if let usage = answer.usage {
                    Text(Self.tokens(usage))
                        .font(.apogeeMeta)
                        .foregroundStyle(Palette.textTertiary)
                }
                if answer.cutOff {
                    // Stopped at its output cap, not where the model ended
                    // it (APG-25): said, and Continue offered while no turn
                    // has followed it.
                    HStack(spacing: Spacing.s) {
                        Label("Cut off: the answer reached its length limit", systemImage: "scissors")
                            .font(.apogeeMeta)
                            .foregroundStyle(Palette.warning)
                        if model.canContinue(item.id) {
                            Button("Continue") { model.continueAnswer() }
                                .disabled(!model.transcript.acceptsInput)
                                .help("Asks the model to go on from where the answer stopped")
                        }
                    }
                }
            }
        case .notice(let text):
            QuietLine(symbol: "info.circle", text: text)
        case .warning(let text):
            // What the read of the saved conversation could not carry over,
            // in the CLI's words: a gap in the turns below.
            Label(text, systemImage: "exclamationmark.triangle")
                .font(.apogeeMeta)
                .foregroundStyle(Palette.warning)
                .textSelection(.enabled)
        case .recalled(let recall):
            VStack(alignment: .leading, spacing: Spacing.xxs) {
                QuietLine(symbol: "clock.arrow.circlepath", text: recall.summary)
                ForEach(recall.chats, id: \.id) { chat in
                    Button(chat.name) { model.onAction?(.openChat(chat.id)) }
                        .buttonStyle(.link)
                        .font(.apogeeMeta)
                        .padding(.leading, Spacing.l)
                        .help("Open this session")
                }
            }
        case .sources(let sources):
            SourcesRow(sources: sources)
        case .question(let card):
            QuestionCardView(card: card) { model.answer(item.id, with: $0) }
        case .permission(let card):
            PermissionCardView(card: card) { model.answer(item.id, with: [$0]) }
        case .error(let message):
            Card(accent: Palette.error) {
                CardLabel(text: "The turn failed")
                Text(message)
                    .font(.apogeeBody)
                    .foregroundStyle(Palette.textPrimary)
                    .textSelection(.enabled)
                if model.lastSent != nil && item.id == model.transcript.items.last?.id {
                    Button("Try again") { model.retry() }
                        .disabled(!model.transcript.acceptsInput)
                }
            }
        case .notSent(let text):
            // The turn above never reached the child: said so, and sent again
            // once a child takes it (GUI 6a).
            Card(accent: Palette.warning) {
                CardLabel(text: "Not sent")
                Text("apogee had stopped taking input, so this message never reached it.")
                    .font(.apogeeBody)
                    .foregroundStyle(Palette.textPrimary)
                if model.canResend(item.id) {
                    Button("Send again") { model.resend(text) }
                        .disabled(!model.transcript.acceptsInput)
                        .help("Sends the message above again, as typed")
                }
            }
        case .stopped:
            QuietLine(symbol: "stop.circle", text: "stopped")
        case .unanswered:
            QuietLine(symbol: "stop.circle", text: "no answer kept: the turn was cancelled or failed")
        case .divider(let text):
            // Where the live session takes over: the turns above were read
            // back from the saved conversation.
            HStack(spacing: Spacing.s) {
                Rectangle().fill(Palette.border).frame(height: 1)
                Label(text, systemImage: "arrow.up")
                    .font(.apogeeMeta)
                    .foregroundStyle(Palette.textTertiary)
                    .fixedSize()
                Rectangle().fill(Palette.border).frame(height: 1)
            }
            .padding(.vertical, Spacing.xs)
            .accessibilityElement(children: .combine)
        case .todo(let items):
            Card {
                CardLabel(text: "Plan")
                ForEach(Array(items.enumerated()), id: \.offset) { _, entry in
                    Label(entry.text, systemImage: Self.symbol(entry.state))
                        .font(.apogeeBody)
                        .foregroundStyle(entry.state == "done" ? Palette.textTertiary : Palette.textPrimary)
                }
            }
        case .unknown(let type):
            QuietLine(symbol: "questionmark.circle", text: "apogee said something this app does not know yet: \(type)")
        case .ended(let ending):
            EndedCard(
                ending: ending, restart: model.start,
                chooseModel: ending.atLaunch && model.launchModel != nil ? { model.presenting = .settings } : nil,
                isLast: item.id == model.transcript.items.last?.id)
        }
    }

    static func tokens(_ usage: Usage) -> String {
        [usage.inputTokens.map { "\($0) in" }, usage.outputTokens.map { "\($0) out" }]
            .compactMap { $0 }.joined(separator: " · ")
    }

    static func symbol(_ state: String) -> String {
        switch state {
        case "done": "checkmark.circle"
        case "active": "circle.dotted"
        default: "circle"
        }
    }
}

/// The excerpts a turn drew on, numbered as the answer cites them.
struct SourcesRow: View {
    let sources: [Source]

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: Spacing.xs) {
            Image(systemName: "text.quote")
                .foregroundStyle(Palette.textTertiary)
            FlowChips(items: sources.enumerated().map { index, source in
                "[\(index + 1)] \(source.file)" + (source.place.map { " · \($0)" } ?? "")
            })
        }
        .font(.apogeeMeta)
        .accessibilityElement(children: .combine)
        .accessibilityLabel("Sources: " + sources.map(\.file).joined(separator: ", "))
    }
}

/// Chips that wrap to the width they have.
struct FlowChips: View {
    let items: [String]

    var body: some View {
        ViewThatFits(in: .horizontal) {
            HStack(spacing: Spacing.xs) { chips }
            VStack(alignment: .leading, spacing: Spacing.xs) { chips }
        }
    }

    private var chips: some View {
        ForEach(items, id: \.self) { item in
            Text(item)
                .foregroundStyle(Palette.textSecondary)
                .padding(.horizontal, Spacing.s)
                .padding(.vertical, Spacing.xxs)
                .background(Palette.control, in: RoundedRectangle(cornerRadius: Radius.chip))
        }
    }
}

/// A line the session said for the user: quiet, kept.
struct QuietLine: View {
    let symbol: String
    let text: String

    var body: some View {
        Label(text, systemImage: symbol)
            .font(.apogeeMeta)
            .foregroundStyle(Palette.textTertiary)
            .textSelection(.enabled)
    }
}

/// A turn's thinking section: open while live, closed to one line after.
struct ActivityView: View {
    let activity: Activity
    @State private var expanded = false

    var body: some View {
        DisclosureGroup(isExpanded: Binding(get: { activity.live || expanded }, set: { expanded = $0 })) {
            VStack(alignment: .leading, spacing: Spacing.xs) {
                if !activity.reasoning.isEmpty {
                    Text(activity.reasoning)
                        .font(.apogeeSmall)
                        .foregroundStyle(Palette.textSecondary)
                        .textSelection(.enabled)
                }
                ForEach(Array(activity.lines.enumerated()), id: \.offset) { _, line in
                    HStack(alignment: .firstTextBaseline, spacing: Spacing.s) {
                        // A play's stage, marked where it stands: the line is the CLI's.
                        if let stage = PlayNarration.stage(line) {
                            Text("\(stage.index)/\(stage.count)")
                                .font(.apogeeMeta.monospacedDigit())
                                .foregroundStyle(Palette.accent)
                        }
                        Text(line)
                            .font(.apogeeCode)
                            .foregroundStyle(Palette.textSecondary)
                            .textSelection(.enabled)
                    }
                }
            }
            .padding(.top, Spacing.xs)
        } label: {
            HStack(spacing: Spacing.s) {
                if activity.live {
                    Circle().fill(Palette.accent).frame(width: 6, height: 6)
                }
                Text(Self.summary(activity))
                    .font(.apogeeMeta)
                    .foregroundStyle(Palette.textTertiary)
            }
        }
    }

    static func summary(_ activity: Activity) -> String {
        if let play = activity.play {
            return play.summary(live: activity.live)
        }
        var parts = [activity.live ? "thinking" : "thought"]
        if activity.budgetReached { parts.append("budget reached") }
        if !activity.lines.isEmpty {
            parts.append("\(activity.lines.count) \(activity.lines.count == 1 ? "step" : "steps")")
        }
        return parts.joined(separator: " · ")
    }
}

/// The session is over: why, the details behind it, and a way on. A launch
/// the CLI refused -- no session spoke, its one line on stderr (since its M29
/// a model named with `-m` that can't start among them) -- is 1g's failed
/// state: the CLI's words, and Try again, which launches it again as it was
/// (GUI M13).
struct EndedCard: View {
    let ending: Ending
    /// Starts the session again: a saved conversation resumed, one never
    /// saved afresh -- the same launch, flags and all.
    let restart: () -> Void
    /// For a refused launch that named its model: the session settings, to
    /// choose another for the next launch.
    var chooseModel: (() -> Void)?
    /// Whether it is the conversation's last row: a refusal's way on is
    /// offered there only, as a failed turn's Try again is.
    var isLast = true

    var body: some View {
        Card(accent: ending.reason == .finished ? Palette.border : Palette.error) {
            CardLabel(text: ending.atLaunch ? "Refused at launch" : "Session ended")
            Text(ending.message)
                .font(.apogeeBody)
                .foregroundStyle(Palette.textPrimary)
                .textSelection(.enabled)
            if !ending.details.isEmpty && ending.details.trimmingCharacters(in: .whitespacesAndNewlines) != ending.message {
                DisclosureGroup("Details") {
                    Text(ending.details)
                        .font(.apogeeCode)
                        .foregroundStyle(Palette.textSecondary)
                        .textSelection(.enabled)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                .font(.apogeeMeta)
            }
            if !ending.atLaunch {
                // A saved conversation is resumed; one never saved starts afresh.
                Button("Start again", action: restart)
            } else if isLast {
                HStack(spacing: Spacing.m) {
                    Button("Try again", action: restart)
                    if let chooseModel { Button("Choose a model…", action: chooseModel) }
                }
            }
        }
    }
}

#if DEBUG
#Preview("A turn that asked, wrote and answered") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    let transcript = SessionPreview.folded(SessionPreview.mockActor, typed: SessionPreview.noteTurn, answers: SessionPreview.noteAnswers)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(transcript.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("Recalled chats, and the sources drawn on") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.recalledAndSources.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("A plan drawn in place, among notices") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.plan.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("An answer and its tokens") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.answered.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("The turn failed") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.failed.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("Stopped mid-answer") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.stopped.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("A tools turn: what its tools did, and a turn that ran none") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.toolsTurns.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("Cut off at the length limit -- Continue, the session taking turns") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.cutOff.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
    .task { await SessionPreview.ready(model) }
}

#Preview("Not sent: a stop closed the child's input first -- Send again, the session taking turns") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.notSent.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
    .task { await SessionPreview.ready(model) }
}

#Preview("Not sent, the session not back yet: Send again waits") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.notSent.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("Opened in a project: the session's notices") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    let transcript = SessionPreview.folded(SessionPreview.executeProject, typed: "hi")
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(transcript.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("The earlier turns read back, then a live one") {
    let model = SessionPreview.session(SessionPreview.resumedChat)
    let transcript = SessionPreview.folded(SessionPreview.resumedChat, typed: SessionPreview.resumedTurn, earlier: SessionPreview.savedChat)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(transcript.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("A markdown answer, live") {
    let model = SessionPreview.session(SessionPreview.markdownAnswer)
    ScrollView {
        VStack(alignment: .leading, spacing: Spacing.m) {
            ForEach(SessionPreview.markdownLive.items) { TranscriptRow(item: $0, model: model) }
        }
        .frame(width: 720)
        .padding(Spacing.xl)
    }
    .frame(height: 900)
}

#Preview("A markdown answer, mid-stream: its fence open") {
    let model = SessionPreview.session(SessionPreview.markdownAnswer)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.markdownOpenFence.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("A markdown answer, read back") {
    let model = SessionPreview.session(SessionPreview.markdownAnswer)
    ScrollView {
        VStack(alignment: .leading, spacing: Spacing.m) {
            ForEach(SessionPreview.markdownResumed.items) { TranscriptRow(item: $0, model: model) }
        }
        .frame(width: 720)
        .padding(Spacing.xl)
    }
    .frame(height: 900)
}

#Preview("A code answer, live: each fence coloured by its language") {
    let model = SessionPreview.session(SessionPreview.codeAnswer)
    ScrollView {
        VStack(alignment: .leading, spacing: Spacing.m) {
            ForEach(SessionPreview.codeLive.items) { TranscriptRow(item: $0, model: model) }
        }
        .frame(width: 720)
        .padding(Spacing.xl)
    }
    .frame(height: 900)
}

#Preview("A code answer, read back: coloured as it was live") {
    let model = SessionPreview.session(SessionPreview.codeAnswer)
    ScrollView {
        VStack(alignment: .leading, spacing: Spacing.m) {
            ForEach(SessionPreview.codeResumed.items) { TranscriptRow(item: $0, model: model) }
        }
        .frame(width: 720)
        .padding(Spacing.xl)
    }
    .frame(height: 900)
}

#Preview("Resumed with no read: the turns kept, not shown") {
    let model = SessionPreview.session(SessionPreview.resumedChat)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.folded(SessionPreview.resumedChat).items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("Read back with a gap: the CLI's warning, then the resume's notice") {
    let model = SessionPreview.session(SessionPreview.resumedWarnings)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.warned.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("Read back by an apogee before 55b: its stderr's warning") {
    let model = SessionPreview.session(SessionPreview.resumedWarningsOlder)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.warnedOlder.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("What this app does not know yet") {
    let model = SessionPreview.session(SessionPreview.mockActor)
    VStack(alignment: .leading, spacing: Spacing.m) {
        ForEach(SessionPreview.unknown.items) { TranscriptRow(item: $0, model: model) }
    }
    .frame(width: 720)
    .padding(Spacing.xl)
}

#Preview("The excerpts, numbered") {
    SourcesRow(sources: SessionPreview.sources)
        .padding(Spacing.xl)
}

#Preview("Chips on one line") {
    FlowChips(items: SessionPreview.plays.prefix(3).map(\.name))
        .font(.apogeeMeta)
        .padding(Spacing.xl)
}

#Preview("Chips wrapped to a narrow width") {
    FlowChips(items: SessionPreview.plays.map(\.name))
        .font(.apogeeMeta)
        .frame(width: 280)
        .padding(Spacing.xl)
}

#Preview("A quiet line") {
    QuietLine(symbol: "info.circle", text: "persona: coder, the shipped coding prompt, in every request -- -s replaces it")
        .padding(Spacing.xl)
}

#Preview("Thinking, open while live") {
    let transcript = SessionPreview.folded(SessionPreview.mockActor, typed: SessionPreview.noteTurn, silentFrom: "question")
    ActivityView(activity: SessionPreview.activity(transcript))
        .frame(width: 640)
        .padding(Spacing.xl)
}

#Preview("Thought, closed to its line") {
    let transcript = SessionPreview.folded(SessionPreview.mockActor, typed: SessionPreview.noteTurn, answers: SessionPreview.noteAnswers)
    ActivityView(activity: SessionPreview.activity(transcript))
        .frame(width: 640)
        .padding(Spacing.xl)
}

#Preview("A play, its stage live") {
    let transcript = SessionPreview.folded(SessionPreview.executePlay, typed: SessionPreview.playTurn, silentFrom: "answer_start")
    ActivityView(activity: SessionPreview.activity(transcript))
        .frame(width: 640)
        .padding(Spacing.xl)
}

#Preview("A play, played") {
    let transcript = SessionPreview.folded(SessionPreview.executePlay, typed: SessionPreview.playTurn)
    ActivityView(activity: SessionPreview.activity(transcript))
        .frame(width: 640)
        .padding(Spacing.xl)
}

#Preview("The model's own play") {
    let transcript = SessionPreview.folded(SessionPreview.executeOrchestrate, typed: "go")
    ActivityView(activity: SessionPreview.activity(transcript))
        .frame(width: 640)
        .padding(Spacing.xl)
}

#Preview("Ended") {
    EndedCard(ending: SessionPreview.finished) {}
        .frame(width: 640)
        .padding(Spacing.xl)
}

#Preview("Ended: failed, the details behind it") {
    EndedCard(ending: SessionPreview.failedEnding) {}
        .frame(width: 640)
        .padding(Spacing.xl)
}

#Preview("Refused at launch: apogee's words, Try again, and another model") {
    EndedCard(ending: SessionPreview.refusedEnding, restart: {}, chooseModel: {})
        .frame(width: 640)
        .padding(Spacing.xl)
}
#endif
