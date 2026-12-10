import BusinessReads
import BusinessSession
import DataProtocol
import InfrastructureProcess
import PresentationSession
import Testing

/// The transcript is a pure function of the session's events and the user's
/// acts: every test here is a scripted sequence and what it folds to.
@Suite("Transcript")
struct TranscriptTests {
    func lastID(_ transcript: Transcript) -> Int { transcript.items.last!.id }

    @Test("the mock-actor conversation folds to the rows a person should see, each state from its event")
    func mockActor() {
        var transcript = Transcript()
        #expect(transcript.status == .connecting)
        var statuses: [Transcript.Status] = []
        for line in mockActorLines {
            transcript.apply(decoded(line))
            statuses.append(transcript.status)
            let type = JSONValue.parse(line)?["type"]?.stringValue
            if type == "session" {
                #expect(transcript.status == .ready)
                #expect(transcript.model == "actor")
                #expect(transcript.userSent("Write me a note.") == 1)
            }
            if type == "question" {
                #expect(transcript.status == .waiting(turn: 1))
                let card = transcript.items.last!
                if case .permission = card.content {
                    transcript.answered(card.id, with: ["yes"])
                } else {
                    transcript.answered(card.id, with: ["todo.md"])
                }
                #expect(transcript.status == .working(turn: 1))
            }
        }
        #expect(shape(transcript) == [
            "user: Write me a note.",
            "activity: They want a note written. I should ask what to call it.|",
            "question: todo.md",
            "activity: |",
            "permission: yes",
            "activity: |[tool] write_file",
            "answer: I wrote todo.md with one item: buy milk.",
        ])
        #expect(statuses.contains(.thinking(turn: 1)))
        #expect(statuses.contains(.answering(turn: 1)))
        #expect(transcript.status == .ready)
        #expect(transcript.acceptsInput)
    }

    @Test("a resumed conversation says its earlier turns are kept but not shown; a new one says nothing")
    func resumedSaysSo() {
        var resumed = Transcript()
        resumed.apply(.event(EventDecoder.decode(line: #"{"type":"session","protocol_version":1,"model":"m","next_turn":4}"#)))
        #expect(shape(resumed) == [
            "notice: resumed: 3 earlier turns of this conversation aren't shown here -- apogee keeps them, and the model still has them"
        ])
        #expect(resumed.status == .ready)
        var one = Transcript()
        one.apply(.event(EventDecoder.decode(line: #"{"type":"session","protocol_version":1,"model":"m","next_turn":2}"#)))
        #expect(shape(one) == ["notice: resumed: 1 earlier turn of this conversation isn't shown here -- apogee keeps it, and the model still has it"])
        var fresh = Transcript()
        fresh.apply(.event(EventDecoder.decode(line: #"{"type":"session","protocol_version":1,"model":"m","next_turn":1}"#)))
        #expect(fresh.items.isEmpty)
    }

    @Test("the answer shown is exactly its deltas joined")
    func deltasJoined() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.userSent("hi")
        for line in [
            #"{"type":"answer_start","turn":1}"#, #"{"type":"answer_delta","text":"caf","turn":1}"#,
            #"{"type":"answer_delta","text":"é ok","turn":1}"#, #"{"type":"answer_end","turn":1}"#,
            #"{"type":"result","text":"café ok","turn":1,"usage":{"input_tokens":4,"output_tokens":2}}"#,
        ] {
            transcript.apply(decoded(line))
        }
        #expect(shape(transcript) == ["user: hi", "answer: café ok"])
        guard case .answer(let answer) = transcript.items.last?.content else { return }
        #expect(answer.usage == Usage(inputTokens: 4, outputTokens: 2))
    }

    @Test("a result with no deltas before it still shows its answer")
    func droppedDeltas() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.userSent("hi")
        transcript.apply(decoded(#"{"type":"result","text":"whole","turn":1}"#))
        #expect(shape(transcript) == ["user: hi", "answer: whole"])
    }

    @Test("a cancel mid-stream: stopping until the result says so, the partial answer kept, the turn marked")
    func cancelled() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.userSent("long story")
        transcript.apply(decoded(#"{"type":"answer_start","turn":1}"#))
        transcript.apply(decoded(#"{"type":"answer_delta","text":"Once ","turn":1}"#))
        #expect(transcript.turnInFlight)
        transcript.cancelling()
        #expect(transcript.status == .stopping(turn: 1))
        transcript.apply(decoded(#"{"type":"answer_delta","text":"upon","turn":1}"#))
        #expect(transcript.status == .stopping(turn: 1))
        #expect(!transcript.turnInFlight)
        transcript.apply(decoded(#"{"type":"result","text":"Once upon","finish_reason":"cancelled","turn":1}"#))
        #expect(shape(transcript) == ["user: long story", "answer: Once upon", "stopped"])
        #expect(transcript.status == .ready)
    }

    @Test("an answer its result says reached the length limit is marked cut off; one that stopped is not (APG-25)")
    func cutOff() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.userSent("explain it at length")
        for line in [
            #"{"type":"answer_start","turn":1}"#, #"{"type":"answer_delta","text":"by using Form for","turn":1}"#,
            #"{"type":"answer_end","turn":1}"#,
            #"{"type":"result","text":"by using Form for","finish_reason":"length","turn":1,"usage":{"input_tokens":40,"output_tokens":8192}}"#,
        ] {
            transcript.apply(decoded(line))
        }
        #expect(shape(transcript) == ["user: explain it at length", "answer cut off: by using Form for"])
        #expect(transcript.status == .ready)
        #expect(transcript.answeredTurns == 1, "an answer cut off is still an answered turn")
        transcript.userSent(SessionViewModel.continuation)
        transcript.apply(decoded(#"{"type":"result","text":"standard spacing.","finish_reason":"stop","turn":2}"#))
        #expect(shape(transcript).suffix(2) == ["user: Please continue.", "answer: standard spacing."])
        // A result with no answer drawn and no text marks nothing.
        transcript.userSent("again")
        transcript.apply(decoded(#"{"type":"result","text":"","finish_reason":"length","turn":3}"#))
        #expect(shape(transcript).last == "user: again")
    }

    @Test("every turn of a tools session says what its tools did beside its answer; a turn that ran none says so (APG-34)")
    func toolsTurns() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m","capabilities":{"tools":true}}"#))
        transcript.userSent("make it a package")
        for line in [
            #"{"type":"tool_call","id":"c1","name":"write_file","state":"done","target":"/w/Package.swift","turn":1}"#,
            #"{"type":"answer_start","turn":1}"#, #"{"type":"answer_delta","text":"Wrote it.","turn":1}"#,
            #"{"type":"answer_end","turn":1}"#,
            #"{"type":"result","text":"Wrote it.","finish_reason":"stop","turn":1,"tools":{"ran":5,"failed":1,"files_changed":["/w/Package.swift","/w/Sources/App.swift","/w/Sources/Model.swift","/w/Sources/View.swift"],"commands":["swift build"]}}"#,
        ] {
            transcript.apply(decoded(line))
        }
        #expect(
            shape(transcript).last
                == "answer: Wrote it. [5 tools ran (1 failed) · changed Package.swift, App.swift, Model.swift and 1 more · ran swift build]")
        // The ticket's turn: edits claimed, no tool run.
        transcript.userSent("turn this demo into a real xcode project that I can run")
        for line in [
            #"{"type":"answer_start","turn":2}"#,
            #"{"type":"answer_delta","text":"I've updated the following files to make the project ready for Xcode.","turn":2}"#,
            #"{"type":"answer_end","turn":2}"#,
            #"{"type":"result","text":"I've updated the following files to make the project ready for Xcode.","finish_reason":"stop","turn":2,"tools":{"ran":0,"failed":0,"files_changed":[],"commands":[]}}"#,
        ] {
            transcript.apply(decoded(line))
        }
        #expect(
            shape(transcript).last
                == "answer: I've updated the following files to make the project ready for Xcode. [No tools ran this turn; no files changed]")
        guard case .answer(let claimed) = transcript.items.last?.content else {
            Issue.record("no answer")
            return
        }
        #expect(claimed.toolsLine?.noneRan == true)
        // A turn whose tools ran and whose answer is empty still says it.
        transcript.userSent("just write it")
        transcript.apply(
            decoded(#"{"type":"result","text":"","finish_reason":"stop","turn":3,"tools":{"ran":1,"failed":0,"files_changed":["/w/a.txt"],"commands":[]}}"#))
        #expect(shape(transcript).last == "answer:  [1 tool ran · changed a.txt]")
        #expect(transcript.answeredTurns == 3)
    }

    @Test("a result that says nothing of tools -- no tools session, or an older binary -- draws no tools row (APG-34)")
    func noToolsSaid() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.userSent("hello")
        transcript.apply(decoded(#"{"type":"result","text":"hi","finish_reason":"stop","turn":1}"#))
        #expect(shape(transcript) == ["user: hello", "answer: hi"])
        guard case .answer(let answer) = transcript.items.last?.content else {
            Issue.record("no answer")
            return
        }
        #expect(answer.toolsLine == nil)
        // An empty result saying nothing of tools still draws nothing.
        transcript.userSent("again")
        transcript.apply(decoded(#"{"type":"result","text":"","finish_reason":"stop","turn":2}"#))
        #expect(shape(transcript).last == "user: again")
    }

    @Test("the tools line's help names every file and command whole (APG-34)")
    func toolsDetail() {
        let line = ToolsLine(TurnTools(ran: 2, failed: 0, filesChanged: ["/w/Sources/App.swift"], commands: ["xcodebuild -scheme Demo build"]))
        #expect(line.text == "2 tools ran · changed App.swift · ran xcodebuild -scheme Demo build")
        #expect(line.detail == "changed /w/Sources/App.swift\nran xcodebuild -scheme Demo build")
        #expect(!line.noneRan)
        let refused = ToolsLine(TurnTools(ran: 0, failed: 2, filesChanged: [], commands: []))
        #expect(refused.text == "No tools ran this turn (2 calls refused or failed); no files changed")
        #expect(refused.detail.isEmpty)
    }

    @Test("a failed turn shows the CLI's words exactly, and the input is the user's again")
    func error() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.userSent("hi")
        transcript.apply(decoded(#"{"type":"thinking","turn":1}"#))
        transcript.apply(decoded(#"{"type":"error","message":"anthropic: 529 overloaded -- try again in a minute","turn":1}"#))
        #expect(shape(transcript) == ["user: hi", "activity: |", "error: anthropic: 529 overloaded -- try again in a minute"])
        #expect(transcript.status == .ready)
    }

    @Test("a tool call's states (the CLI's 56a) add no row: the call is its tool_status line, as before them")
    func toolCallsAddNoRow() {
        let turn = [
            #"{"type":"thinking","turn":1}"#,
            #"{"type":"tool_call","id":"c1","name":"read_file","state":"pending","target":"notes.md","turn":1}"#,
            #"{"type":"tool_status","text":"[tool] read_file","turn":1}"#,
            #"{"type":"tool_call","id":"c1","name":"read_file","state":"running","target":"notes.md","turn":1}"#,
            #"{"type":"tool_call","id":"c1","name":"read_file","state":"done","target":"notes.md","turn":1}"#,
            #"{"type":"tool_call","id":"c2","name":"nonesuch","state":"pending","turn":1}"#,
            #"{"type":"tool_call","id":"c2","name":"nonesuch","state":"failed","turn":1}"#,
            #"{"type":"answer_delta","text":"It says hi.","turn":1}"#,
            #"{"type":"result","text":"It says hi.","finish_reason":"stop","turn":1}"#,
        ]
        func folded(_ lines: [String]) -> Transcript {
            var transcript = Transcript()
            transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
            transcript.userSent("what do my notes say?")
            for line in lines { transcript.apply(decoded(line)) }
            return transcript
        }
        let withCalls = folded(turn)
        let without = folded(turn.filter { !$0.contains(#""type":"tool_call""#) })
        #expect(shape(withCalls) == ["user: what do my notes say?", "activity: |[tool] read_file", "answer: It says hi."])
        #expect(shape(withCalls) == shape(without))
        #expect(withCalls.status == .ready)
    }

    @Test("what this client does not know is a quiet row, never dropped")
    func unknownRows() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.apply(decoded(#"{"type":"hologram","turn":1}"#))
        transcript.apply(decoded("not json at all"))
        transcript.apply(decoded(#"{"type":"task_round","task_id":"t"}"#))
        #expect(shape(transcript) == ["unknown: hologram", "unknown: a line that is not JSON", "unknown: task_round"])
    }

    @Test("a session that fails ends with its message and the stderr behind it, and takes no more input")
    func endedFailed() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        var tail = BoundedTail()
        tail.append(.init("loading\nfatal: the model went away\n".utf8))
        transcript.apply(.ended(SessionEnd(reason: .failed, exit: ChildExit(reason: .exited, status: 2), stderrTail: tail)))
        #expect(shape(transcript) == ["ended: apogee exited with status 2: fatal: the model went away"])
        guard case .ended(let ending) = transcript.items.last?.content else { return }
        #expect(ending.details == "loading\nfatal: the model went away\n")
        #expect(transcript.status == .ended)
        #expect(!transcript.acceptsInput)
    }

    // MARK: - 6a, finding 5: a dead child's answer stops streaming

    /// A transcript whose answer has streamed `Totals:` and a table row, and
    /// whose child then says nothing more: no `answer_end`, no `result`.
    func streamedTotals() -> Transcript {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"local"}"#))
        transcript.userSent("Totals by quarter?")
        transcript.apply(decoded(#"{"type":"answer_start","turn":1}"#))
        transcript.apply(decoded(#"{"type":"answer_delta","text":"Totals:\n| Q1 | 42 |","turn":1}"#))
        #expect(shape(transcript) == ["user: Totals by quarter?", "answer streaming: Totals:\n| Q1 | 42 |"])
        return transcript
    }

    @Test("a child that dies mid-answer -- crashed, killed when a Stop's grace ran out -- leaves the answer finished, so its held-back last line is drawn")
    func deathFinishesTheAnswer() {
        var transcript = streamedTotals()
        var tail = BoundedTail()
        tail.append(.init("Killed: 9\n".utf8))
        transcript.apply(.ended(SessionEnd(reason: .failed, exit: ChildExit(reason: .signalled, status: 9), stderrTail: tail)))
        #expect(shape(transcript) == [
            "user: Totals by quarter?", "answer: Totals:\n| Q1 | 42 |", "ended: apogee ended by signal 9: Killed: 9",
        ], "finished: the row the model wrote is drawn, not held back")
    }

    @Test("a child ended to free it mid-answer is paused with the answer finished; a resume's range opens on finished rows")
    func pauseFinishesTheAnswer() {
        var transcript = streamedTotals()
        transcript.paused()
        #expect(shape(transcript) == ["user: Totals by quarter?", "answer: Totals:\n| Q1 | 42 |"])
        transcript.reopening()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"local","next_turn":2}"#))
        #expect(!transcript.items.contains { if case .answer(let answer) = $0.content { !answer.finished } else { false } }, "every range's answers finished")
    }

    @Test("a binary that will not start says why")
    func couldNotStart() {
        var transcript = Transcript()
        transcript.apply(.ended(SessionEnd(reason: .couldNotStart, exit: nil, stderrTail: BoundedTail(), detail: "permission denied")))
        #expect(shape(transcript) == ["ended: apogee could not be started: permission denied"])
    }

    @Test("the plan is drawn in place, and what was recalled is said once, quietly")
    func todoAndNotices() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.userSent("plan it")
        transcript.apply(decoded(#"{"type":"memory","chats":2,"decisions":1,"turn":1}"#))
        transcript.apply(decoded(#"{"type":"todo","items":[{"text":"a","state":"active"}],"turn":1}"#))
        transcript.apply(decoded(#"{"type":"notice","text":"context budget: 2 earlier exchanges not sent","turn":1}"#))
        transcript.apply(decoded(#"{"type":"todo","items":[{"text":"a","state":"done"},{"text":"b","state":"active"}],"turn":1}"#))
        #expect(shape(transcript) == [
            "user: plan it", "notice: recalled 2 earlier chats and 1 decision", "todo: a,b",
            "notice: context budget: 2 earlier exchanges not sent",
        ])
    }

    @Test("a question asked while a cancel is on its way leaves the turn stopping")
    func questionWhileStopping() {
        var transcript = Transcript()
        transcript.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m"}"#))
        transcript.userSent("go")
        transcript.apply(decoded(#"{"type":"thinking","turn":1}"#))
        transcript.cancelling()
        transcript.apply(decoded(#"{"type":"question","turn":1,"questions":[{"question":"?"}]}"#))
        #expect(transcript.status == .stopping(turn: 1))
    }

    // MARK: - A saved conversation's earlier turns (M7)

    /// The recorded conversation's earlier turns, as the transcript draws them.
    static let earlierShape = [
        "notice: attached to the chat: /Users/someone/Documents/report.md (1 file, 71 bytes)",
        "notice: history compacted; what came before is this summary:\nThey asked how to write a note; a short list, the date first.",
        "answer: Then write the date first, as 2026-10-22.",
        "user: Which port does the dev server use?",
        "answer: The dev server listens on port 8080.",
        "user: What is in notes.md?",
        #"activity: |[tool] read_file {"path":"Documents/notes.md"} -- returned 30 bytes"#,
        "answer: notes.md holds two items: **buy milk** and *call the plumber*.",
        "user: Is the launch still on?",
        "unanswered",
        "user: What does the report I attached say?",
        "notice: attached: /Users/someone/Documents/report.md (1 file, 71 bytes)",
        "answer: The report says the launch moved to **November**:\n\n- the beta ends on 2026-10-31\n- the launch is on 2026-11-12",
        "divider: earlier in this conversation",
    ]

    @Test("the earlier turns read back fold to rows drawn as live ones, the divider, then a live turn numbered next -- and no notice")
    func earlierThenLive() {
        var transcript = Transcript()
        transcript.earlier(savedChat)
        #expect(shape(transcript) == Self.earlierShape)
        #expect(transcript.items.map(\.turn) == [nil, 2, 2, 3, 3, 4, 4, 4, 4, 4, 5, 5, 5, nil])
        #expect(transcript.status == .connecting, "the rows are drawn; the session has not spoken")
        let earlier = transcript.items.count
        for line in resumedChatLines {
            transcript.apply(decoded(line))
            if JSONValue.parse(line)?["type"]?.stringValue == "session" {
                #expect(transcript.status == .ready)
                #expect(transcript.items.count == earlier, "no notice: the turns are shown")
                #expect(transcript.userSent(resumedTurn) == 6, "numbered on from the session's next_turn")
            }
        }
        #expect(Array(shape(transcript).dropFirst(earlier)) == [
            "user: Thanks -- anything else?",
            "activity: |utility — restating the follow-up to rank the tools, with helper",
            "answer: Nothing else: the beta ends on 2026-10-31, and the launch is on 2026-11-12.",
        ])
        #expect(transcript.items.dropFirst(earlier).allSatisfy { $0.turn == 6 })
        #expect(savedChat.turns.last?.turn == 5, "the read's last turn is one before the live one")
        #expect(!shape(transcript).contains { $0.contains("aren't shown") })
        #expect(transcript.status == .ready)
        guard case .activity(let tools) = transcript.items[6].content else {
            Issue.record("the tool call is an activity row")
            return
        }
        #expect(!tools.live, "folded, as a finished turn's is")
        #expect(tools.typed == "What is in notes.md?")
    }

    @Test("a binary without chats show: the recorded resumed session says its turns are kept, as today")
    func olderBinaryNotice() {
        var transcript = Transcript()
        transcript.apply(decoded(resumedChatLines[0]))
        #expect(shape(transcript) == [
            "notice: resumed: 5 earlier turns of this conversation aren't shown here -- apogee keeps them, and the model still has them"
        ])
    }

    @Test("a markdown answer folds to one answer, exactly its deltas, streaming until its end; read back by chats show it is the same text")
    func markdownLiveAndReadBack() throws {
        let lines = recorded("data/protocol/Fixtures/markdown-answer.jsonl").split(separator: "\n").map(String.init)
        let turn = "My scraper's TaskGroup dies when one host times out. How do I keep the batch going?"
        let result = try #require(lines.lazy.compactMap { JSONValue.parse($0) }.first { $0["type"]?.stringValue == "result" }?["text"]?.stringValue)
        var live = Transcript()
        var finished: [Bool] = []
        for line in lines {
            live.apply(decoded(line))
            if JSONValue.parse(line)?["type"]?.stringValue == "session" { live.userSent(turn) }
            if case .answer(let answer)? = live.items.last?.content { finished.append(answer.finished) }
        }
        #expect(shape(live) == ["user: \(turn)", "activity: |", "answer: \(result)"])
        #expect(finished.filter { !$0 }.count == 151, "streaming from its start through all 150 deltas: the row reads its edge tolerantly")
        #expect(finished.last == true, "finished once it ended: the row reads it whole")

        let shown = try #require(ReadDocument(text: recorded("business/reads/Fixtures/chats-show-markdown.json")))
        let chat = try #require(SavedChat(document: shown))
        var resumed = Transcript()
        resumed.earlier(chat)
        #expect(shape(resumed) == ["user: \(turn)", "answer: \(result)", "divider: \(Transcript.earlierDivider)"])
    }

    @Test("an answer with fenced code in several languages folds to one answer, its deltas exactly, streaming until its end; read back by chats show it is the same text, so its code colours alike live and resumed")
    func codeLiveAndReadBack() throws {
        let lines = recorded("data/protocol/Fixtures/code-answer.jsonl").split(separator: "\n").map(String.init)
        let turn = "Show me the retry everywhere it runs: the scraper, the app, the browser, the worker, the shell, the settings and the patch."
        let result = try #require(lines.lazy.compactMap { JSONValue.parse($0) }.first { $0["type"]?.stringValue == "result" }?["text"]?.stringValue)
        var live = Transcript()
        var finished: [Bool] = []
        for line in lines {
            live.apply(decoded(line))
            if JSONValue.parse(line)?["type"]?.stringValue == "session" { live.userSent(turn) }
            if case .answer(let answer)? = live.items.last?.content { finished.append(answer.finished) }
        }
        #expect(shape(live) == ["user: \(turn)", "activity: |", "answer: \(result)"])
        #expect(finished.filter { !$0 }.count == 374, "streaming from its start through all 373 deltas")
        #expect(finished.last == true)
        for fence in ["```python", "```swift", "```ts", "```rust", "```bash", "```json", "```diff", "```\nattempt 0", "```elixir"] {
            #expect(result.contains(fence), "\(fence)")
        }

        let shown = try #require(ReadDocument(text: recorded("business/reads/Fixtures/chats-show-code.json")))
        let chat = try #require(SavedChat(document: shown))
        var resumed = Transcript()
        resumed.earlier(chat)
        #expect(shape(resumed) == ["user: \(turn)", "answer: \(result)", "divider: \(Transcript.earlierDivider)"])
    }

    @Test("earlier turns go only into a transcript with no rows: one with its own keeps them; an empty read draws nothing")
    func earlierOnlyIntoAnEmptyTranscript() throws {
        var kept = Transcript()
        kept.apply(decoded(#"{"type":"session","protocol_version":1,"model":"m","next_turn":1}"#))
        kept.userSent("hello")
        kept.apply(decoded(#"{"type":"result","text":"hi","turn":1}"#))
        let before = kept
        kept.earlier(savedChat)
        #expect(kept == before)

        let document = try #require(ReadDocument(text: #"{"object":"chat","id":"c1","turns":[]}"#))
        let none = try #require(SavedChat(document: document))
        var empty = Transcript()
        empty.earlier(none)
        #expect(empty.items.isEmpty)
        empty.apply(decoded(resumedChatLines[0]))
        #expect(shape(empty).count == 1 && shape(empty)[0].hasPrefix("notice: resumed: 5 earlier turns"), "nothing to show: the notice stands")
    }
}
