#include "httpserver/machine_sessions.h"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <iomanip>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>

#include "contracts/suggested_command.h"
#include "httpserver/scope_file.h"
#include "scope/scope.h"
#include "tasks/event_log.h"
#include "tls/identity.h"

namespace apogee::httpserver {

namespace {

using Ordered = nlohmann::ordered_json;

/// The most of a child's stderr kept: its last line is what a refused
/// launch says.
constexpr std::size_t kTailBytes = std::size_t{8} * 1024;
/// How long one read of the child waits before it looks again.
constexpr std::chrono::milliseconds kSlice{100};
/// How long one read of a link waits before `serve` looks again.
constexpr std::chrono::milliseconds kLinkSlice{250};
/// What a minted id of a session with no chat begins with.
constexpr std::string_view kPrivatePrefix = "private-";

[[nodiscard]] std::string dump(const Ordered& line) {
    return line.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

/// One of the network transport's own events (`machine/protocol`'s
/// `kNetworkOutbound`), its `type` first.
[[nodiscard]] Ordered net_event(std::string_view type) {
    Ordered event = Ordered::object();
    event["type"] = std::string{type};
    return event;
}

[[nodiscard]] std::string refused_line(std::string_view reason, std::string_view line_id = {}) {
    Ordered event = net_event("net_refused");
    event["reason"] = std::string{reason};
    if (!line_id.empty()) {
        event["line_id"] = std::string{line_id};
    }
    return dump(event);
}

[[nodiscard]] std::string string_field(const nlohmann::json& object, std::string_view key) {
    const auto found = object.find(std::string{key});
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

/// What a new session is named until its child names its chat.
constexpr std::string_view kNewPrefix = "net-";

[[nodiscard]] std::string mint_id(std::string_view prefix) {
    const std::string bytes = tls::random_bytes(6);
    std::ostringstream out;
    out << prefix << std::hex << std::setfill('0');
    for (const char byte : bytes) {
        out << std::setw(2) << static_cast<unsigned>(static_cast<unsigned char>(byte));
    }
    return out.str();
}

[[nodiscard]] std::filesystem::path canonical_or_empty(const std::filesystem::path& path) {
    std::error_code code;
    std::filesystem::path out = std::filesystem::canonical(path, code);
    return code ? std::filesystem::path{} : out;
}

}  // namespace

std::string with_seq(std::string_view line, std::int64_t seq) {
    return tasks::with_seq(line, seq);
}

bool under_workspace(const std::filesystem::path& cwd,
                     const std::vector<std::filesystem::path>& workspaces) {
    const std::filesystem::path real = canonical_or_empty(cwd);
    if (real.empty()) {
        return false;
    }
    for (const std::filesystem::path& workspace : workspaces) {
        const std::filesystem::path root = canonical_or_empty(workspace);
        if (root.empty()) {
            continue;
        }
        auto inner = real.begin();
        bool inside = true;
        for (auto part = root.begin(); part != root.end(); ++part, ++inner) {
            if (inner == real.end() || *inner != *part) {
                inside = false;
                break;
            }
        }
        if (inside) {
            return true;
        }
    }
    return false;
}

/// Who holds a network session (63a): an app by its name (59f), a member's
/// device by `person:<id>` -- every credential of theirs reaches it -- and
/// the owner's devices by nothing (empty).
[[nodiscard]] std::string held_key(const secrets::DeviceView& caller) {
    if (caller.is_app()) {
        return caller.name;
    }
    return caller.person.empty() ? std::string{} : "person:" + caller.person;
}

/// Whose a link is (63d): its credential's person -- a member's id, or empty
/// for the owner's devices and apps and a link the gate named no one for.
[[nodiscard]] std::string link_person(MachineLink& link) {
    const std::optional<secrets::DeviceView> caller = link.credential();
    return caller.has_value() ? caller->person : std::string{};
}

/// The person a link's answer is said to be from, by name.
[[nodiscard]] std::string link_person_name(MachineLink& link) {
    const std::optional<secrets::DeviceView> caller = link.credential();
    if (caller.has_value() && !caller->person.empty() && !caller->person_name.empty()) {
        return caller->person_name;
    }
    return caller.has_value() && !caller->person.empty() ? caller->person
                                                         : std::string{secrets::kOwnerShown};
}

/// Whether the key holds a member's session (63a).
[[nodiscard]] bool members_key(std::string_view key) {
    return key.starts_with("person:");
}

/// One live network session: its child, its numbered log, and the devices
/// attached to it.
/// Why an app's `tools` line is refused (60c), or empty: it may offer its
/// own tools only where its scope grants `tools:client`, and only its own --
/// each definition marked `runs: client`.
[[nodiscard]] std::string app_tools_refusal(const secrets::DeviceView& caller,
                                            const Ordered& line) {
    if (!scope::has_tool_class(caller.scope.value_or(secrets::AppScope{}), "client")) {
        return scope::scope_refused("offering its own tools", caller.name, "tools:client");
    }
    const auto tools = line.find("tools");
    const bool all_client = tools == line.end() || !tools->is_array() ||
                            std::ranges::all_of(*tools, [](const Ordered& entry) {
                                return entry.is_object() && entry.contains("runs") &&
                                       entry["runs"].is_string() &&
                                       entry["runs"].get<std::string>() == "client";
                            });
    if (!all_client) {
        return "an app's tools line declares its own tools alone, each marked runs: client "
               "(60c) -- a device's own files and shell are a paired device's (60b)";
    }
    return {};
}

class NetworkSession {
public:
    enum class State : std::uint8_t { Running, Waiting, Idle };

    NetworkSession(std::string id, std::string command, bool private_chat,
                   std::unique_ptr<platform::ChildProcess> child,
                   const MachineSessionsOptions& options, std::shared_ptr<void> channel = nullptr)
        : id_{std::move(id)},
          command_{std::move(command)},
          private_{private_chat},
          options_{options},
          child_{std::move(child)},
          channel_{std::move(channel)},
          last_activity_{std::chrono::steady_clock::now()} {
        stderr_reader_ = std::thread{[this] { drain_stderr(); }};
        reader_ = std::thread{[this] { read_events(); }};
    }

    ~NetworkSession() {
        end();
        if (child_->wait_for_exit(std::chrono::seconds{10}) == std::nullopt) {
            child_->terminate();
        }
        if (reader_.joinable()) {
            reader_.join();
        }
        if (stderr_reader_.joinable()) {
            stderr_reader_.join();
        }
        // The channel's host goes before the child it reads (59c).
        channel_.reset();
    }

    NetworkSession(const NetworkSession&) = delete;
    NetworkSession& operator=(const NetworkSession&) = delete;
    NetworkSession(NetworkSession&&) = delete;
    NetworkSession& operator=(NetworkSession&&) = delete;

    /// Waits for the child's `session` event; false, with `why`, when it
    /// ended first or said nothing in time.
    bool wait_open(std::chrono::milliseconds timeout, std::string& why) {
        std::unique_lock lock{mutex_};
        if (!changed_.wait_for(lock, timeout, [this] { return opened_ || ended_; })) {
            why =
                "it said nothing in " +
                std::to_string(std::chrono::duration_cast<std::chrono::seconds>(timeout).count()) +
                " s";
            lock.unlock();
            child_->terminate();
            return false;
        }
        if (opened_) {
            return true;
        }
        lock.unlock();
        why = last_stderr_line();
        if (why.empty()) {
            why = "it ended before it opened";
        }
        return false;
    }

    [[nodiscard]] std::string id() {
        const std::lock_guard lock{mutex_};
        return id_;
    }

    [[nodiscard]] bool is_private() const noexcept {
        return private_;
    }

    [[nodiscard]] bool ended() {
        const std::lock_guard lock{mutex_};
        return ended_;
    }

    /// Replays from `after` and attaches `link`, as one step: no live event
    /// can fall between the replay and the first live one.
    void attach(MachineLink& link, std::optional<std::int64_t> after) {
        const std::lock_guard lock{mutex_};
        last_activity_ = std::chrono::steady_clock::now();
        const std::int64_t cursor = after.value_or(0);
        const std::int64_t first_kept = log_.empty() ? next_seq_ : log_.front().seq;
        const std::int64_t from = std::max<std::int64_t>(cursor + 1, 2);
        if (from < first_kept && from < next_seq_) {
            (void)link.send(session_text_);
            Ordered gap = net_event("net_replay_gap");
            gap["from"] = from;
            gap["to"] = first_kept - 1;
            if (!private_) {
                gap["read"] = harness::render(harness::SuggestedCommand{
                    .verbs = {"chats", "show"},
                    .parts = {harness::operand(id_),
                              harness::option("--output-format", std::string{"json"})}});
            }
            (void)link.send(dump(gap));
        } else if (cursor < 1) {
            (void)link.send(session_text_);
        }
        const bool own = link_person(link) == person_;
        for (const Entry& entry : log_) {
            if (entry.seq > cursor && (own || !is_question(entry.text))) {
                (void)link.send(entry.text);
            }
        }
        if (std::ranges::find(links_, &link) == links_.end()) {
            links_.push_back(&link);
        }
        Ordered connected = net_event("net_connected");
        connected["session"] = id_;
        connected["command"] = command_;
        connected["state"] = state_name();
        connected["last_seq"] = next_seq_ - 1;
        connected["device"] = link.device();
        nlohmann::json devices = nlohmann::json::array();
        for (MachineLink* attached : links_) {
            devices.push_back(attached->device());
        }
        connected["devices"] = devices;
        (void)link.send(dump(connected));
    }

    void detach(MachineLink& link) {
        const std::lock_guard lock{mutex_};
        std::erase(links_, &link);
        if (question_.has_value() && question_->owner == &link) {
            question_->owner = nullptr;
        }
        withdraw_if_gone(link.device());
        last_activity_ = std::chrono::steady_clock::now();
    }

    /// A session line from an attached device, `line_id` already taken off.
    void take(MachineLink& link, const Ordered& line, const std::string& line_id) {
        const std::lock_guard lock{mutex_};
        last_activity_ = std::chrono::steady_clock::now();
        if (!line_id.empty()) {
            if (seen_ids_.contains(line_id)) {
                return;  // a resend after a reconnect
            }
            seen_ids_.insert(line_id);
            id_order_.push_back(line_id);
            while (id_order_.size() > options_.line_ids_kept) {
                seen_ids_.erase(id_order_.front());
                id_order_.pop_front();
            }
        }
        const std::string type = line.value("type", "");
        if (type == "tools" || type == "tool_result" || type == "tool_progress") {
            take_device_line(link, line, type);
            return;
        }
        const std::string text = dump(line);
        if (type == "cancel") {
            write_child(text);
            return;
        }
        if (type == "answer") {
            answer(link, text);
            return;
        }
        if (open_turn_) {
            // A line the child read while a question waits would be dropped
            // there: held until the turn ends, then written in order.
            held_.push_back(text);
            return;
        }
        write_line(type, text);
    }

    /// `net_end`, `serve` stopping, or an eviction: the child's stdin
    /// closed, as any driver ends machine mode.
    void end() {
        const std::lock_guard lock{mutex_};
        if (ending_) {
            return;
        }
        ending_ = true;
        held_.clear();
        child_->close_stdin();
    }

    /// The app this session was started for (59f), its grant then, and the
    /// grant's file -- removed once the child has gone.
    void set_app(std::string app, secrets::AppScope grant, std::shared_ptr<ScopeFile> file) {
        const std::lock_guard lock{mutex_};
        app_ = std::move(app);
        grant_ = std::move(grant);
        scope_file_ = std::move(file);
    }

    [[nodiscard]] std::string app() {
        const std::lock_guard lock{mutex_};
        return app_;
    }

    /// Whose session this is (63d): the person of the link that started it
    /// -- a member's id, or empty for the owner's -- and their name. Its
    /// questions go to that person's links alone, and only they answer.
    void set_person(std::string person, std::string name) {
        const std::lock_guard lock{mutex_};
        person_ = std::move(person);
        person_name_ = std::move(name);
    }

    [[nodiscard]] std::string person() {
        const std::lock_guard lock{mutex_};
        return person_;
    }

    /// The owner's view of a member's session (63d): that it is there and
    /// what state it is in -- never its question, devices or position.
    [[nodiscard]] nlohmann::json listed_for_owner() {
        const std::lock_guard lock{mutex_};
        nlohmann::json out = nlohmann::json::object();
        out["id"] = id_;
        out["command"] = command_;
        out["state"] = state_name();
        out["person"] = person_name_;
        if (private_) {
            out["private"] = true;
        }
        return out;
    }

    [[nodiscard]] secrets::AppScope grant() {
        const std::lock_guard lock{mutex_};
        return grant_;
    }

    [[nodiscard]] nlohmann::json listed() {
        const std::lock_guard lock{mutex_};
        nlohmann::json out = nlohmann::json::object();
        out["id"] = id_;
        out["command"] = command_;
        out["state"] = state_name();
        nlohmann::json devices = nlohmann::json::array();
        for (MachineLink* link : links_) {
            devices.push_back(link->device());
        }
        out["devices"] = devices;
        out["last_seq"] = next_seq_ - 1;
        if (private_) {
            out["private"] = true;
        }
        if (question_.has_value()) {
            out["question"] = nlohmann::json{{"kind", question_->kind},
                                             {"tool", question_->tool},
                                             {"target", question_->target},
                                             {"header", question_->header},
                                             {"seq", question_->seq}};
        }
        return out;
    }

    [[nodiscard]] bool evictable(std::chrono::minutes ttl,
                                 std::chrono::steady_clock::time_point now) {
        const std::lock_guard lock{mutex_};
        return !ended_ && !ending_ && links_.empty() && !open_turn_ && !question_.has_value() &&
               now - last_activity_ >= ttl;
    }

    void wait_ended(std::chrono::milliseconds budget) {
        std::unique_lock lock{mutex_};
        if (!changed_.wait_for(lock, budget, [this] { return ended_; })) {
            lock.unlock();
            child_->terminate();
        }
    }

private:
    struct Entry {
        std::int64_t seq = 0;
        std::string text{};
        std::optional<std::int64_t> turn{};
    };

    struct Question {
        std::int64_t seq = 0;
        std::size_t remaining = 1;
        MachineLink* owner = nullptr;
        std::string kind{};
        std::string tool{};
        std::string target{};
        std::string header{};
    };

    [[nodiscard]] std::string state_name() const {
        if (question_.has_value()) {
            return "waiting";
        }
        return open_turn_ ? "running" : "idle";
    }

    /// Under `mutex_`: a device's own tools' line (60b) -- `tools`,
    /// `tool_result`, `tool_progress` -- named for the device that sent it,
    /// whatever it says, and written at once: a result answers a call the
    /// turn waits on, so it is never held. An app's (60c) declares its own
    /// tools alone, each marked `runs: client`, and only where its scope
    /// grants `tools:client`.
    void take_device_line(MachineLink& link, Ordered line, const std::string& type) {
        if (const std::optional<secrets::DeviceView> caller = link.credential();
            caller.has_value() && caller->is_app() && type == "tools") {
            if (const std::string refused = app_tools_refusal(*caller, line); !refused.empty()) {
                (void)link.send(refused_line(refused));
                return;
            }
        }
        line["device"] = link.device();
        if (type == "tools") {
            const auto tools = line.find("tools");
            if (tools != line.end() && tools->is_array() && !tools->empty()) {
                declared_.insert(link.device());
            } else {
                declared_.erase(link.device());
            }
            // Only the relay says a device's connection dropped.
            line.erase("disconnected");
        }
        write_child(dump(line));
    }

    /// Under `mutex_`: a device that declared tools and has no connection
    /// left here (60b) -- dropped, left or revoked -- has them withdrawn for
    /// it, so its call in flight fails with its outcome unknown.
    void withdraw_if_gone(const std::string& device) {
        if (!declared_.contains(device)) {
            return;
        }
        const bool still_here = std::ranges::any_of(
            links_, [&device](MachineLink* link) { return link->device() == device; });
        if (still_here) {
            return;
        }
        declared_.erase(device);
        Ordered withdrawn = Ordered::object();
        withdrawn["type"] = "tools";
        withdrawn["device"] = device;
        withdrawn["tools"] = Ordered::array();
        withdrawn["disconnected"] = true;
        write_child(dump(withdrawn));
    }

    /// Under `mutex_`: a line the child addressed to one device (60b) --
    /// `tool_request`, `tool_cancel` -- sent to that device's connections
    /// alone, unnumbered and never logged: no other device sees it, and a
    /// replay never runs a call twice.
    void route_device_line(const nlohmann::json& event, const std::string& line) {
        const std::string device = string_field(event, "device");
        std::vector<MachineLink*> refused;
        for (MachineLink* link : links_) {
            if (link->device() == device && !deliver(*link, line)) {
                refused.push_back(link);
            }
        }
        for (MachineLink* link : refused) {
            std::erase(links_, link);
            withdraw_if_gone(link->device());
        }
    }

    /// Under `mutex_`.
    void write_child(const std::string& text) {
        if (!ending_) {
            (void)child_->write_stdin(text + "\n");
        }
    }

    /// Under `mutex_`: a line written now, a `user` line opening a turn.
    void write_line(const std::string& type, const std::string& text) {
        if (type == "user") {
            open_turn_ = true;
        }
        write_child(text);
    }

    /// Under `mutex_`: the held lines, in order, until one opens a turn.
    void flush_held() {
        while (!held_.empty() && !open_turn_) {
            const std::string text = std::move(held_.front());
            held_.pop_front();
            const nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
            write_line(parsed.is_object() ? string_field(parsed, "type") : std::string{}, text);
        }
    }

    /// Under `mutex_`: an `answer` -- the first device's taken, every other
    /// device told `net_answered`.
    void answer(MachineLink& link, const std::string& text) {
        // Only the session's person answers it (63d): checked here, of the
        // answering link itself, whatever let it attach. Never written.
        if (link_person(link) != person_) {
            (void)link.send(refused_line("not your session"));
            if (options_.on_log) {
                options_.on_log("device " + link.device() + "'s answer refused: not its session");
            }
            return;
        }
        if (!question_.has_value()) {
            if (answered_.has_value()) {
                (void)deliver(link, *answered_);
                return;
            }
            write_child(text);
            return;
        }
        Question& question = *question_;
        if (question.owner == nullptr && !taken_) {
            question.owner = &link;
            taken_ = true;
            Ordered answered = net_event("net_answered");
            answered["question_seq"] = question.seq;
            answered["device"] = link.device();
            answered["person"] = link_person_name(link);
            answered_ = record(dump(answered), std::nullopt, /*parsed_line=*/false);
        } else if (question.owner != &link) {
            if (answered_.has_value()) {
                (void)deliver(link, *answered_);
            }
            return;
        }
        write_child(text);
        if (question.remaining > 1) {
            --question.remaining;
            return;
        }
        question_.reset();
    }

    /// Under `mutex_`: `text` logged with the next `seq` and sent to every
    /// device attached; the line as sent.
    std::string record(const std::string& text, std::optional<std::int64_t> turn,
                       bool parsed_line) {
        const std::int64_t seq = next_seq_++;
        std::string numbered = parsed_line ? with_seq(text, seq) : text;
        if (!parsed_line) {
            nlohmann::ordered_json event = Ordered::parse(text);
            event["seq"] = seq;
            numbered = dump(event);
        }
        if (seq == 1 && session_text_.empty()) {
            session_text_ = numbered;
        } else {
            log_.push_back(Entry{.seq = seq, .text = numbered, .turn = turn});
            log_bytes_ += numbered.size();
            trim();
        }
        // A question goes to the session's person's links alone (63d): its
        // path, command or diff is theirs.
        const bool question =
            parsed_line && text.find("\"question\"") != std::string::npos && is_question(text);
        std::vector<MachineLink*> refused;
        for (MachineLink* link : links_) {
            if (question && link_person(*link) != person_) {
                continue;
            }
            if (!deliver(*link, numbered)) {
                refused.push_back(link);
            }
        }
        for (MachineLink* link : refused) {
            std::erase(links_, link);
            withdraw_if_gone(link->device());
        }
        return numbered;
    }

    [[nodiscard]] static bool is_question(const std::string& text) {
        const nlohmann::json event = nlohmann::json::parse(text, nullptr, false);
        return event.is_object() && string_field(event, "type") == "question";
    }

    /// Under `mutex_`: one line to one device, if it is still paired; a
    /// revoked device is told so and closed.
    bool deliver(MachineLink& link, const std::string& text) {
        if (!link.admitted()) {
            (void)link.send(refused_line("device revoked"));
            link.close("device revoked");
            if (options_.on_log) {
                options_.on_log("device " + link.device() + " revoked while attached");
            }
            return false;
        }
        // An app's session whose scope was narrowed since it started (59f):
        // the app is shut out at the next event; attaching again is held to
        // the new scope.
        if (!app_.empty()) {
            if (const std::optional<secrets::DeviceView> now = link.credential();
                now.has_value() && now->scope.has_value() &&
                !scope::still_covers(*now->scope, grant_)) {
                (void)link.send(refused_line("scope changed"));
                link.close("scope changed");
                if (options_.on_log) {
                    options_.on_log("app " + link.device() + " shut out of " + id_ +
                                    ": its scope changed");
                }
                return false;
            }
        }
        return link.send(text);
    }

    /// Under `mutex_`: past the cap, the oldest events go -- never the
    /// `session` event (kept apart) nor one of the open turn.
    void trim() {
        while (log_bytes_ > options_.replay_bytes && !log_.empty()) {
            const Entry& oldest = log_.front();
            if (open_turn_ && oldest.turn.has_value() && *oldest.turn == current_turn_) {
                return;
            }
            log_bytes_ -= oldest.text.size();
            log_.pop_front();
        }
    }

    void handle(const std::string& line) {
        const nlohmann::json event = nlohmann::json::parse(line, nullptr, false);
        const std::lock_guard lock{mutex_};
        last_activity_ = std::chrono::steady_clock::now();
        std::optional<std::int64_t> turn;
        std::string type;
        if (event.is_object()) {
            type = string_field(event, "type");
            const auto found = event.find("turn");
            if (found != event.end() && found->is_number_integer()) {
                turn = found->get<std::int64_t>();
                current_turn_ = *turn;
            }
        }
        if (type == "tool_request" || type == "tool_cancel") {
            route_device_line(event, line);
            return;
        }
        if (type == "session" && !opened_) {
            const std::string chat_id = string_field(event, "chat_id");
            if (!private_ && !chat_id.empty()) {
                id_ = chat_id;
            }
            opened_ = true;
            changed_.notify_all();
        }
        if (type == "question") {
            Question question;
            question.seq = next_seq_;
            question.kind = string_field(event, "kind");
            question.tool = string_field(event, "tool");
            question.target = string_field(event, "target");
            const auto questions = event.find("questions");
            if (questions != event.end() && questions->is_array() && !questions->empty()) {
                question.remaining = questions->size();
                if ((*questions)[0].is_object()) {
                    question.header = string_field((*questions)[0], "header");
                }
            }
            question_ = question;
            answered_.reset();
            taken_ = false;
        }
        (void)record(line, turn, /*parsed_line=*/true);
        if (type == "result" || type == "error") {
            open_turn_ = false;
            question_.reset();
            flush_held();
        }
    }

    void read_events() {
        std::string pending;
        std::string chunk;
        for (;;) {
            const platform::ReadStatus status = child_->read_stdout(chunk, kSlice);
            if (status == platform::ReadStatus::Data) {
                pending += chunk;
                for (std::size_t end = pending.find('\n'); end != std::string::npos;
                     end = pending.find('\n')) {
                    std::string line = pending.substr(0, end);
                    pending.erase(0, end + 1);
                    if (!line.empty()) {
                        handle(line);
                    }
                }
                continue;
            }
            if (status == platform::ReadStatus::Eof || status == platform::ReadStatus::Error) {
                break;
            }
        }
        if (!pending.empty()) {
            handle(pending);
        }
        if (stderr_reader_.joinable()) {
            stderr_reader_.join();
        }
        (void)child_->wait_for_exit(std::chrono::seconds{10});
        const std::lock_guard lock{mutex_};
        ended_ = true;
        question_.reset();
        held_.clear();
        for (MachineLink* link : links_) {
            link->close("the session ended");
        }
        links_.clear();
        changed_.notify_all();
    }

    void drain_stderr() {
        std::string chunk;
        for (;;) {
            const platform::ReadStatus status = child_->read_stderr(chunk, kSlice);
            if (status == platform::ReadStatus::Data) {
                const std::lock_guard lock{tail_mutex_};
                tail_ += chunk;
                if (tail_.size() > kTailBytes) {
                    tail_.erase(0, tail_.size() - kTailBytes);
                }
                continue;
            }
            if (status == platform::ReadStatus::Eof || status == platform::ReadStatus::Error) {
                return;
            }
        }
    }

    [[nodiscard]] std::string last_stderr_line() {
        const std::lock_guard lock{tail_mutex_};
        std::string_view tail{tail_};
        while (!tail.empty() &&
               (tail.back() == '\n' || tail.back() == '\r' || tail.back() == ' ')) {
            tail.remove_suffix(1);
        }
        const std::size_t cut = tail.rfind('\n');
        return std::string{cut == std::string_view::npos ? tail : tail.substr(cut + 1)};
    }

    std::string id_;
    std::string command_;
    bool private_ = false;
    const MachineSessionsOptions& options_;
    std::unique_ptr<platform::ChildProcess> child_;
    /// What serves its model channel, when it has one (59c).
    std::shared_ptr<void> channel_;
    /// An app's session (59f): its name, its grant at the start, the file.
    std::string app_;
    secrets::AppScope grant_;
    std::shared_ptr<ScopeFile> scope_file_;
    /// The session's person (63d), and their name.
    std::string person_;
    std::string person_name_;

    std::mutex mutex_;
    std::condition_variable changed_;
    bool opened_ = false;
    bool ended_ = false;
    bool ending_ = false;
    std::string session_text_;
    std::deque<Entry> log_;
    std::size_t log_bytes_ = 0;
    std::int64_t next_seq_ = 1;
    std::vector<MachineLink*> links_;
    bool open_turn_ = false;
    std::int64_t current_turn_ = 0;
    std::optional<Question> question_;
    /// The last question's `net_answered`, as logged, and whether a device
    /// has taken it.
    std::optional<std::string> answered_;
    bool taken_ = false;
    std::deque<std::string> held_;
    std::set<std::string, std::less<>> seen_ids_;
    /// The devices that declared tools in this session (60b), by name.
    std::set<std::string, std::less<>> declared_;
    std::deque<std::string> id_order_;
    std::chrono::steady_clock::time_point last_activity_;

    std::mutex tail_mutex_;
    std::string tail_;

    std::thread reader_;
    std::thread stderr_reader_;
};

MachineSessions::MachineSessions(MachineSessionsOptions options) : options_{std::move(options)} {
    if (!options_.start_child) {
        options_.start_child = [](const platform::ChildCommand& command, std::string& error) {
            return platform::start_child(command, error);
        };
    }
}

MachineSessions::~MachineSessions() {
    end_all();
}

std::shared_ptr<NetworkSession> MachineSessions::find(const std::string& id) {
    const std::lock_guard lock{mutex_};
    std::erase_if(sessions_, [](const auto& entry) { return entry.second->ended(); });
    const auto found = sessions_.find(id);
    return found == sessions_.end() ? nullptr : found->second;
}

std::string MachineSessions::refuse_launch(const nlohmann::json& line, std::string& cwd) const {
    for (const std::string_view key : {"command", "model", "suite", "permission_mode", "cwd"}) {
        const auto found = line.find(std::string{key});
        if (found != line.end() && !found->is_string()) {
            return "net_connect: '" + std::string{key} + "' must be a string";
        }
    }
    const auto is_private = line.find("private");
    if (is_private != line.end() && !is_private->is_boolean()) {
        return "net_connect: 'private' must be true or false";
    }
    const std::string command = string_field(line, "command");
    if (!command.empty() && command != "chat" && command != "execute") {
        return "net_connect: command must be chat or execute, not '" + command + "'";
    }
    if (string_field(line, "permission_mode") == "bypass") {
        return "net_connect: permission_mode bypass is refused over the network -- nobody at the "
               "server's keyboard can allow it; choose manual, accept-edits, plan or dont-ask";
    }
    if (options_.workspaces.empty()) {
        return "this server names no workspace for a session to run in (serve --workspace)";
    }
    std::filesystem::path folder = string_field(line, "cwd");
    if (folder.empty()) {
        folder = options_.workspaces.front();
    } else if (folder.is_relative()) {
        folder = options_.workspaces.front() / folder;
    }
    if (!under_workspace(folder, options_.workspaces)) {
        std::string listed;
        for (const std::filesystem::path& workspace : options_.workspaces) {
            listed += (listed.empty() ? "" : ", ") + workspace.string();
        }
        return "net_connect: cwd " + folder.string() +
               " is not a folder under one serve --workspace names (" + listed + ")";
    }
    cwd = canonical_or_empty(folder).string();
    return {};
}

std::string MachineSessions::refuse_for_app(const nlohmann::json& line,
                                            const secrets::DeviceView& app) const {
    const secrets::AppScope scope = app.scope.value_or(secrets::AppScope{});
    if (const std::string model = string_field(line, "model");
        !model.empty() && !scope::has_backend(scope, model)) {
        return app.is_app()
                   ? scope::scope_refused("backend '" + model + "'", app.name, "backend:" + model)
                   : scope::access_refused("backend '" + model + "'", app.person_name,
                                           "backend:" + model);
    }
    if (const std::string suite = string_field(line, "suite"); !suite.empty()) {
        const std::vector<std::string> backends =
            options_.suite_backends ? options_.suite_backends(suite) : std::vector<std::string>{};
        const bool inside =
            !backends.empty() &&
            std::all_of(backends.begin(), backends.end(),
                        [&](const std::string& b) { return scope::has_backend(scope, b); });
        if (!inside) {
            return "the suite '" + suite + "' reaches past app '" + app.name +
                   "''s scope -- name a model of its own instead";
        }
    }
    return {};
}

void MachineSessions::connect(MachineLink& link, const nlohmann::json& line,
                              std::shared_ptr<NetworkSession>& attached) {
    const std::string requested = string_field(line, "session");
    if (requested.empty()) {
        (void)link.send(refused_line(
            "net_connect needs a session: new, a live session's id, or a saved chat's id"));
        return;
    }
    std::optional<std::int64_t> after;
    if (const auto found = line.find("after"); found != line.end()) {
        if (!found->is_number_integer() || found->get<std::int64_t>() < 0) {
            (void)link.send(refused_line("net_connect: 'after' must be a seq, 0 or more"));
            return;
        }
        after = found->get<std::int64_t>();
    }
    // An app (59f) reaches the sessions it started alone, while its scope
    // still covers what each was started with; another's is refused as one
    // that is not there.
    // A member's device (63a) is held the same way, by its person: it
    // reaches what any of that member's credentials started; the owner's
    // devices reach everything but a member's.
    const std::optional<secrets::DeviceView> caller = link.credential();
    const bool app = caller.has_value() && caller->scope.has_value();
    const std::string key = caller.has_value() ? held_key(*caller) : std::string{};
    const std::string not_its_own =
        app ? "net_connect: no live session or saved chat of " +
                  (caller->is_app() ? "app '" + caller->name + "'" : caller->person_name) +
                  " named '" + requested + "'"
            : "net_connect: no live session or saved chat named '" + requested + "'";
    if (requested != "new") {
        if (std::shared_ptr<NetworkSession> live = find(requested)) {
            if (app ? (live->app() != key || !scope::still_covers(*caller->scope, live->grant()))
                    : members_key(live->app())) {
                (void)link.send(refused_line(not_its_own));
                return;
            }
            live->attach(link, after);
            attached = std::move(live);
            if (options_.on_log && !attached->is_private()) {
                options_.on_log("device " + link.device() + " attached to " + requested);
            }
            return;
        }
        if (requested.starts_with(kPrivatePrefix)) {
            (void)link.send(refused_line("a private chat is not saved, so " + requested +
                                         " cannot be resumed -- start a new one"));
            return;
        }
        {
            bool its_own = false;
            {
                const std::lock_guard lock{mutex_};
                const auto found = app_chats_.find(requested);
                its_own = app ? found != app_chats_.end() && found->second == key
                              : found == app_chats_.end() || !members_key(found->second);
            }
            if (!its_own) {
                (void)link.send(refused_line(not_its_own));
                return;
            }
        }
    }
    std::string cwd;
    if (const std::string refusal = refuse_launch(line, cwd); !refusal.empty()) {
        (void)link.send(refused_line(refusal));
        return;
    }
    if (app) {
        if (const std::string refusal = refuse_for_app(line, *caller); !refusal.empty()) {
            (void)link.send(refused_line(refusal));
            return;
        }
    }
    {
        const std::lock_guard lock{mutex_};
        std::erase_if(sessions_, [](const auto& entry) { return entry.second->ended(); });
        if (sessions_.size() + starting_ >= options_.max_sessions) {
            (void)link.send(refused_line(
                "this server runs at most " + std::to_string(options_.max_sessions) +
                " network session" + (options_.max_sessions == 1 ? "" : "s") +
                " at once (serve --max-sessions) -- attach to a live one, or end one"));
            return;
        }
        ++starting_;
    }
    bool still_starting = true;
    const auto done_starting = [this, &still_starting] {
        const std::lock_guard lock{mutex_};
        if (still_starting) {
            still_starting = false;
            --starting_;
        }
    };

    const std::string command =
        string_field(line, "command").empty() ? std::string{"chat"} : string_field(line, "command");
    // A Limited guest's session is never written (63a), as `--private` is.
    const bool private_chat =
        line.value("private", false) || (caller.has_value() && !caller->keeps);
    platform::ChildCommand child = options_.child;
    // An app's grant (59f) on the hidden root flag, before the command: the
    // child's config, tools and recall are held to its scope.
    // A device's child gets a caller file too, with no scope (62f), so its
    // own acts are audited as the device's.
    std::shared_ptr<ScopeFile> scope_file;
    if (caller.has_value()) {
        std::string error;
        scope_file = ScopeFile::write(grant_of(*caller, "harness"), {}, error);
        if (scope_file == nullptr) {
            done_starting();
            (void)link.send(refused_line("the session could not start: " + error));
            return;
        }
        child.arguments.emplace_back(kScopeFileFlag);
        child.arguments.push_back(scope_file->path().string());
    }
    child.arguments.push_back(command);
    child.arguments.insert(child.arguments.end(),
                           {"--input-format", "stream-json", "--output-format", "stream-json",
                            "--tools", "--device-tools"});
    // Each option as `--flag=value`: a value can never be read as a flag.
    if (const std::string model = string_field(line, "model"); !model.empty()) {
        child.arguments.push_back("--model=" + model);
    }
    if (const std::string suite = string_field(line, "suite"); !suite.empty()) {
        child.arguments.push_back("--suite=" + suite);
    }
    if (private_chat) {
        child.arguments.emplace_back("--private");
    }
    if (const std::string mode = string_field(line, "permission_mode"); !mode.empty()) {
        child.arguments.push_back("--permission-mode=" + mode);
    }
    if (requested != "new") {
        child.arguments.push_back("--resume=" + requested);
    }
    child.working_directory = cwd;
    if (options_.channel) {
        // Its model calls through the server's own providers and lanes (59c).
        child.arguments.emplace_back("--model-channel");
        child.channel_variable = "APOGEE_MODEL_CHANNEL";
        child.unset_environment.insert(child.unset_environment.end(),
                                       options_.channel_unset.begin(),
                                       options_.channel_unset.end());
    }

    std::string error;
    std::unique_ptr<platform::ChildProcess> process = options_.start_child(child, error);
    if (process == nullptr) {
        done_starting();
        (void)link.send(refused_line("the session could not start: " + error));
        return;
    }
    // A new session is named by its chat once its child says `session`; a
    // private one, which has none, keeps an id minted here.
    const std::string first_id =
        requested != "new" ? requested : mint_id(private_chat ? kPrivatePrefix : kNewPrefix);
    // Served before the child opens: it waits for the describe to start.
    std::shared_ptr<harness::CallGate> gate =
        caller.has_value() && options_.meter_for ? options_.meter_for(*caller) : nullptr;
    std::shared_ptr<void> channel =
        options_.channel ? options_.channel(*process, "net:" + first_id, std::move(gate)) : nullptr;
    auto session = std::make_shared<NetworkSession>(
        first_id, command, private_chat, std::move(process), options_, std::move(channel));
    std::string why;
    if (!session->wait_open(options_.open_timeout, why)) {
        done_starting();
        (void)link.send(refused_line("the session could not start: " + why));
        return;
    }
    const std::string id = session->id();
    if (app) {
        session->set_app(key, *caller->scope, std::move(scope_file));
    }
    session->set_person(caller.has_value() ? caller->person : std::string{},
                        caller.has_value() ? caller->person_name : std::string{});
    std::shared_ptr<NetworkSession> existing;
    {
        const std::lock_guard lock{mutex_};
        if (still_starting) {
            still_starting = false;
            --starting_;
        }
        if (app && !private_chat) {
            app_chats_[id] = key;
        }
        const auto found = sessions_.find(id);
        if (found != sessions_.end() && !found->second->ended()) {
            existing = found->second;
        } else {
            sessions_[id] = session;
        }
    }
    if (existing != nullptr) {
        // A chat already live, resumed by its name: attached, never started
        // twice. The second child ends having answered nothing.
        session->end();
        session = existing;
    }
    session->attach(link, after);
    attached = std::move(session);
    if (options_.on_log && !private_chat) {
        options_.on_log("device " + link.device() + " started " + command + " " + id);
    }
}

namespace {

/// A task's log followed for one connection (59e), on a thread of its own so
/// the connection is still read -- a `net_leave`, a new `net_connect`, the
/// close -- while it waits for the task's next line.
class TaskFollow {
public:
    TaskFollow() = default;

    ~TaskFollow() {
        stop();
    }

    TaskFollow(const TaskFollow&) = delete;
    TaskFollow& operator=(const TaskFollow&) = delete;
    TaskFollow(TaskFollow&&) = delete;
    TaskFollow& operator=(TaskFollow&&) = delete;

    void start(MachineLink& link, const MachineSessionsOptions& options, std::string person,
               std::string task_id, std::int64_t after, const std::atomic<bool>& stopping) {
        stop();
        halted_ = std::make_shared<std::atomic<bool>>(false);
        std::shared_ptr<std::atomic<bool>> halted = halted_;
        if (options.on_log) {
            options.on_log("device " + link.device() + " attached to task " + task_id);
        }
        thread_ = std::thread{[&link, &options, &stopping, halted, person = std::move(person),
                               task_id = std::move(task_id), after]() {
            const std::string refusal = options.task_attach(
                person, task_id, after,
                [&link](std::string_view line) {
                    if (!link.admitted()) {
                        (void)link.send(refused_line("device revoked"));
                        link.close("device revoked");
                        return false;
                    }
                    return link.send(line);
                },
                [&stopping, halted]() { return halted->load() || stopping.load(); });
            if (halted->load()) {
                return;  // the connection moved on: nothing more is said
            }
            if (!refusal.empty()) {
                (void)link.send(refused_line(refusal));
                return;
            }
            link.close("the task's stream ended");
        }};
    }

    void stop() {
        if (halted_ != nullptr) {
            halted_->store(true);
        }
        if (thread_.joinable()) {
            thread_.join();
        }
        halted_.reset();
    }

private:
    std::shared_ptr<std::atomic<bool>> halted_;
    std::thread thread_;
};

}  // namespace

void MachineSessions::serve(MachineLink& link) {
    // The link as one entry of its credential's row (62e), held to its
    // close. The relay knows no peer address: the link names its device.
    std::shared_ptr<ActivityEntry> entry;
    if (options_.activity != nullptr) {
        std::optional<secrets::DeviceView> credential = link.credential();
        if (!credential.has_value()) {
            credential = secrets::DeviceView{.name = link.device(), .kind = "device"};
        }
        entry = options_.activity->begin(caller_view(credential, {}), "GET", "/v1/harness/machine");
        entry->attached();
        entry->status(101);
    }
    std::shared_ptr<NetworkSession> attached;
    TaskFollow follow;
    std::string text;
    while (!stopping_.load()) {
        const LinkRead read = link.receive(text, kLinkSlice);
        if (read == LinkRead::Closed) {
            break;
        }
        if (read == LinkRead::Timeout) {
            if (attached != nullptr && attached->ended()) {
                attached.reset();
            }
            continue;
        }
        if (!link.admitted()) {
            (void)link.send(refused_line("device revoked"));
            link.close("device revoked");
            break;
        }
        Ordered line = Ordered::parse(text, nullptr, false);
        if (line.is_discarded() || !line.is_object() || !line.contains("type") ||
            !line["type"].is_string()) {
            (void)link.send(
                refused_line("a line is one JSON object with a string type, as over stdio"));
            continue;
        }
        std::string line_id;
        if (const auto found = line.find("line_id"); found != line.end()) {
            if (found->is_string()) {
                line_id = found->get<std::string>();
            }
            line.erase("line_id");
        }
        const std::string type = line["type"].get<std::string>();
        if (type == "net_connect") {
            follow.stop();
            if (attached != nullptr) {
                attached->detach(link);
                attached.reset();
            }
            connect(link, nlohmann::json::parse(dump(line)), attached);
            continue;
        }
        if (type == "net_attach") {
            follow.stop();
            if (attached != nullptr) {
                attached->detach(link);
                attached.reset();
            }
            const auto task = line.find("task_id");
            if (task == line.end() || !task->is_string() || task->get<std::string>().empty()) {
                (void)link.send(refused_line("net_attach needs a task_id", line_id));
                continue;
            }
            std::int64_t after = 0;
            if (const auto found = line.find("after"); found != line.end()) {
                if (!found->is_number_integer() || found->get<std::int64_t>() < 0) {
                    (void)link.send(
                        refused_line("net_attach: 'after' must be a seq, 0 or more", line_id));
                    continue;
                }
                after = found->get<std::int64_t>();
            }
            if (!options_.task_attach) {
                (void)link.send(refused_line("this server follows no task's log", line_id));
                continue;
            }
            // Whose folder the task is looked for in (63b): the caller's
            // person's, so another person's task is one that is not there.
            const std::optional<secrets::DeviceView> caller = link.credential();
            const std::string person = caller.has_value() ? caller->person : std::string{};
            // An app follows the tasks it started alone (59f), another's
            // refused as one that is not there.
            if (caller.has_value() && caller->is_app() &&
                (!options_.task_starter ||
                 !secrets::owns_record(options_.task_starter(person, task->get<std::string>()),
                                       *caller))) {
                (void)link.send(refused_line("net_attach: no task of app '" + caller->name +
                                                 "' named '" + task->get<std::string>() + "'",
                                             line_id));
                continue;
            }
            follow.start(link, options_, person, task->get<std::string>(), after, stopping_);
            continue;
        }
        if (type == "net_leave") {
            follow.stop();
            if (attached != nullptr) {
                attached->detach(link);
                attached.reset();
            }
            continue;
        }
        if (type == "net_end" && line.contains("session") && line["session"].is_string()) {
            // The owner's device ending a member's live session (63d): the
            // owner may end it, never answer it, so it never attaches.
            const std::string id = line["session"].get<std::string>();
            const std::optional<secrets::DeviceView> caller = link.credential();
            const bool owners = !caller.has_value() || !caller->scope.has_value();
            std::shared_ptr<NetworkSession> target = owners ? find(id) : nullptr;
            if (target == nullptr || !members_key(target->app())) {
                if (target == nullptr || target != attached) {
                    (void)link.send(refused_line(
                        "net_end: no member's live session named '" + id + "' to end", line_id));
                    continue;
                }
            } else {
                target->end();
                if (options_.on_log) {
                    options_.on_log("device " + link.device() + " ended a member's session");
                }
                continue;
            }
        }
        if (type == "net_end") {
            if (attached == nullptr) {
                (void)link.send(
                    refused_line("net_end: this connection is attached to no session", line_id));
                continue;
            }
            // Still attached: what the child says as it closes reaches the
            // device, and its connection is closed when the session ends.
            attached->end();
            continue;
        }
        if ((type == "tools" || type == "tool_result" || type == "tool_progress") &&
            options_.app_tools_declare) {
            // An app's own tools reach the tasks it started as well as its
            // session (60c); a result for a task's call is the task's alone.
            if (const std::optional<secrets::DeviceView> caller = link.credential();
                caller.has_value() && caller->is_app()) {
                if (type == "tools") {
                    if (const std::string refused = app_tools_refusal(*caller, line);
                        !refused.empty()) {
                        (void)link.send(refused_line(refused, line_id));
                        continue;
                    }
                    Ordered named = line;
                    named["device"] = caller->name;
                    named.erase("disconnected");
                    options_.app_tools_declare(
                        caller->name, &link,
                        [&link](std::string_view out) { return link.send(out); },
                        nlohmann::json::parse(dump(named)));
                    if (attached == nullptr || attached->ended()) {
                        attached.reset();
                        continue;  // declared for its tasks alone
                    }
                } else {
                    Ordered named = line;
                    named["device"] = caller->name;
                    if (options_.app_tools_deliver &&
                        options_.app_tools_deliver(caller->name,
                                                   nlohmann::json::parse(dump(named)))) {
                        continue;
                    }
                }
            }
        }
        if (attached == nullptr || attached->ended()) {
            attached.reset();
            (void)link.send(refused_line(
                "this connection is attached to no session -- send net_connect first", line_id));
            continue;
        }
        attached->take(link, line, line_id);
    }
    follow.stop();
    if (attached != nullptr) {
        attached->detach(link);
    }
    if (options_.app_tools_drop) {
        // Its tasks told: the app's tools are gone with this connection.
        options_.app_tools_drop(&link);
    }
}

nlohmann::json MachineSessions::listing() {
    return listing(secrets::DeviceView{});
}

nlohmann::json MachineSessions::listing(const secrets::DeviceView& caller) {
    std::vector<std::shared_ptr<NetworkSession>> live;
    {
        const std::lock_guard lock{mutex_};
        std::erase_if(sessions_, [](const auto& entry) { return entry.second->ended(); });
        for (const auto& [id, session] : sessions_) {
            live.push_back(session);
        }
    }
    if (caller.scope.has_value()) {
        std::erase_if(live, [&](const std::shared_ptr<NetworkSession>& session) {
            return session->app() != held_key(caller);
        });
    }
    nlohmann::json sessions = nlohmann::json::array();
    for (const std::shared_ptr<NetworkSession>& session : live) {
        // The owner sees that a member's session is there and waiting, never
        // on what (63d): no tool, target, header or device.
        sessions.push_back(!caller.scope.has_value() && members_key(session->app())
                               ? session->listed_for_owner()
                               : session->listed());
    }
    return nlohmann::json{{"object", "list"}, {"sessions", std::move(sessions)}};
}

std::size_t MachineSessions::evict_idle(std::chrono::minutes ttl) {
    return evict_idle(ttl, std::chrono::steady_clock::now());
}

std::size_t MachineSessions::evict_idle(std::chrono::minutes ttl,
                                        std::chrono::steady_clock::time_point now) {
    if (ttl.count() <= 0) {
        return 0;
    }
    std::vector<std::shared_ptr<NetworkSession>> idle;
    {
        const std::lock_guard lock{mutex_};
        for (const auto& [id, session] : sessions_) {
            if (session->evictable(ttl, now)) {
                idle.push_back(session);
            }
        }
    }
    for (const std::shared_ptr<NetworkSession>& session : idle) {
        session->end();
    }
    return idle.size();
}

void MachineSessions::end_all(std::chrono::milliseconds budget) {
    stopping_.store(true);
    std::map<std::string, std::shared_ptr<NetworkSession>, std::less<>> sessions;
    {
        const std::lock_guard lock{mutex_};
        sessions.swap(sessions_);
    }
    for (const auto& [id, session] : sessions) {
        session->end();
    }
    for (const auto& [id, session] : sessions) {
        session->wait_ended(budget);
    }
}

}  // namespace apogee::httpserver
