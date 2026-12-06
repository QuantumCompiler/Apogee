#include "cli/chat_recall.h"

#include <nlohmann/json.hpp>

#include <exception>
#include <fstream>
#include <optional>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

#include "agentloop/embed_func.h"
#include "agentloop/rag.h"
#include "agentloop/recall.h"
#include "ansi/inert.h"
#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "operations/backend_names.h"
#include "operations/retrieval.h"
#include "platform/platform.h"

namespace apogee::commands {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] fs::path pending_dir() {
    return harness::memory_dir() / "pending";
}

/// The process a marker names, or 0 when it names none.
[[nodiscard]] long marker_owner(const fs::path& marker) {
    std::ifstream in{marker};
    long pid = 0;
    in >> pid;
    return in ? pid : 0;
}

/// The embedder recall searches and indexes with: the embedding role's, when
/// it costs nothing per call. Recall is Apogee's own idea and is never billed.
[[nodiscard]] std::optional<agentloop::Embedder> free_embedder(const harness::Harness& harness,
                                                               const harness::Config& config) {
    std::string reason;
    std::optional<agentloop::Embedder> embedder =
        agentloop::resolve_embedder(harness, config, {}, reason);
    if (embedder.has_value() && embedder->metered) {
        return std::nullopt;
    }
    return embedder;
}

}  // namespace

bool recall_due(const logger::Session& session) {
    // Never one deleted while it ran (55b): a deleted chat is recalled no
    // more, and its summary is not written back.
    return !session.private_chat && !session.deleted && session.turns >= agentloop::kRecallMinTurns;
}

fs::path recall_marker(std::string_view chat_id) {
    return pending_dir() / std::string{chat_id};
}

void forget_recall(std::string_view chat_id) {
    agentloop::RecallIndex index{harness::recall_index_path(), std::nullopt};
    (void)index.remove(chat_id);
    std::error_code code;
    fs::remove(recall_marker(chat_id), code);
}

RecallHoldings recall_holdings() {
    RecallHoldings out;
    out.index = harness::recall_index_path();
    out.summaries = agentloop::RecallIndex{out.index, std::nullopt}.chats();
    std::error_code code;
    for (fs::directory_iterator it{pending_dir(), code}, end; !code && it != end;
         it.increment(code)) {
        out.pending += it->is_regular_file(code) ? 1U : 0U;
    }
    return out;
}

std::vector<agentloop::RecallEntry> recall_summaries() {
    return agentloop::RecallIndex{harness::recall_index_path(), std::nullopt}.entries();
}

nlohmann::json recall_view(const RecallHoldings& held,
                           const std::vector<agentloop::RecallEntry>& summaries) {
    nlohmann::json data = nlohmann::json::array();
    for (const agentloop::RecallEntry& summary : summaries) {
        data.push_back(nlohmann::json{{"chat", summary.chat_id},
                                      {"name", summary.title},
                                      {"updated", summary.updated_at},
                                      {"summary", summary.summary}});
    }
    return nlohmann::json{{"object", "list"},
                          {"data", std::move(data)},
                          {"index", held.index.string()},
                          {"pending", held.pending}};
}

std::string recall_row(const agentloop::RecallEntry& summary) {
    // Each part a line (57p): the title a model chose is drawn, never obeyed.
    std::string row = "  " + ansi::inert_line(summary.chat_id);
    for (const std::string* part : {&summary.updated_at, &summary.title}) {
        if (!part->empty()) {
            row += "  " + ansi::inert_line(*part);
        }
    }
    return row;
}

RecallHoldings forget_all_recall() {
    const RecallHoldings held = recall_holdings();
    std::error_code code;
    // The index whole -- its write-ahead files with it -- and every due mark,
    // so nothing is summarised back into it at the next start.
    for (const std::string_view suffix : {"", "-wal", "-shm"}) {
        fs::remove(held.index.string() + std::string{suffix}, code);
    }
    std::vector<fs::path> marks;
    for (fs::directory_iterator it{pending_dir(), code}, end; !code && it != end;
         it.increment(code)) {
        if (it->is_regular_file(code)) {
            marks.push_back(it->path());
        }
    }
    for (const fs::path& mark : marks) {
        fs::remove(mark, code);
    }
    return held;
}

std::string recall_summariser(const harness::Harness& harness, const harness::Config& config,
                              std::string_view conversation, std::string& reason) {
    if (std::string utility = named_utility(config); !utility.empty()) {
        return utility;
    }
    if (!conversation.empty() && !harness.generation_is_metered(conversation)) {
        return std::string{conversation};
    }
    reason = "no utility model is set, and " + std::string{conversation} +
             " is billed per call -- set models.default_utility to summarise with one";
    return {};
}

std::string summarise_for_recall(const harness::Harness& harness, const harness::Config& config,
                                 const logger::Session& session,
                                 const harness::CancellationToken& cancellation) {
    std::string reason;
    const std::string model = recall_summariser(harness, config, session.backend, reason);
    if (model.empty()) {
        return "not summarised for recall: " + reason;
    }
    std::string note;
    const std::optional<std::string> summary =
        agentloop::summarise_chat(harness, model, session.messages, cancellation, note);
    if (!summary.has_value()) {
        return "not summarised for recall: " + note;
    }
    // Deleted while the summary was written (57a): a deleted chat is recalled
    // no more, so its summary is never put back -- and nothing is said of it
    // here, the session's own deleted line saying it once.
    if (logger::filed_and_gone(session)) {
        std::error_code code;
        fs::remove(recall_marker(session.chat_id), code);
        return {};
    }
    agentloop::RecallIndex index{harness::recall_index_path(), free_embedder(harness, config)};
    std::string updated = session.updated_at.empty() ? session.started_at : session.updated_at;
    if (updated.empty()) {
        // A chat summarised at its own exit holds no dates in memory --
        // `save` stamps the file, not the session -- so its index record went
        // undated, and a recalled chat's `updated` with it (found at 52a).
        // The file was saved after its last turn: its dates are the chat's.
        try {
            const logger::Session saved =
                logger::load(session.chat_id, logger::KnownDependencies{}).session;
            updated = saved.updated_at.empty() ? saved.started_at : saved.updated_at;
        } catch (const std::exception&) {
            updated.clear();
        }
    }
    // Named as `chats list` names it (55b): a chat renamed with `chats title`
    // or `/title` is recalled by that name, not the title it was given.
    const agentloop::RecallEntry entry{.chat_id = session.chat_id,
                                       .title = session.display_name(),
                                       .updated_at = std::move(updated),
                                       .summary = *summary};
    if (!index.put(entry, cancellation, note)) {
        return "not summarised for recall: " + note;
    }
    std::error_code code;
    fs::remove(recall_marker(session.chat_id), code);
    // A delete that landed between the check above and the write: its
    // `forget_recall` came first, so the summary just put is taken out again.
    if (logger::filed_and_gone(session)) {
        (void)index.remove(session.chat_id);
        return {};
    }
    return "summarised for recall by " + model + (note.empty() ? "" : " -- " + note);
}

ChatRecall::ChatRecall(const harness::Harness& harness, const harness::Config& config,
                       logger::Session& session, bool enabled)
    : harness_{harness}, config_{config}, session_{session}, enabled_{enabled} {}

Recalled ChatRecall::for_turn(const std::string& query, const agentloop::TurnBudget& budget,
                              std::int64_t share_used, std::string_view rag_collection,
                              const harness::CancellationToken& cancellation,
                              const agentloop::SideCallSink& on_side_call) {
    Recalled out;
    if (!active()) {
        return out;
    }
    std::error_code code;
    if (const fs::path index = harness::recall_index_path(); fs::exists(index, code)) {
        // Through the one retrieval path, as notes on earlier conversations,
        // never this chat's own summary.
        agentloop::RagTurn turn;
        turn.store_path = index;
        turn.question = query;
        turn.limit = agentloop::kRecallItems;
        turn.embedder = free_embedder(harness_, config_);
        turn.rerank_flag = "off";
        turn.budget = budget;
        turn.share_used = share_used;
        turn.exclude_sources = {session_.chat_id};
        turn.header = std::string{agentloop::kRecallHeader};
        turn.harness = &harness_;
        turn.config = &config_;
        turn.cancellation = cancellation;
        turn.on_side_call = on_side_call;
        const agentloop::RagResult result = agentloop::retrieve_for_turn(turn);
        if (result.error.empty() && !result.prefix.empty()) {
            out.prefix = result.prefix;
            out.chats = static_cast<int>(result.chunks);
            out.tokens = result.tokens;
            // Named from the record each summary was indexed with -- the
            // title and date the model was handed in it (52a).
            for (std::size_t i = 0; i < result.sources.size(); ++i) {
                const nlohmann::json record = nlohmann::json::parse(
                    i < result.metadata.size() ? result.metadata[i] : std::string{}, nullptr,
                    false);
                const auto text = [&](std::string_view key) {
                    return record.is_object() && record.contains(key) && record[key].is_string()
                               ? record[key].get<std::string>()
                               : std::string{};
                };
                out.sessions.push_back(agentloop::RecalledChat{.id = result.sources[i].file,
                                                               .name = text("title"),
                                                               .updated = text("updated_at")});
            }
        }
    }
    // Decisions recorded deliberately, with what is left -- unless `auto_rag`
    // has already searched that collection this turn.
    const int left = agentloop::kRecallItems - out.chats;
    if (const std::string knowledge = config_.knowledge.collection();
        left > 0 && knowledge != rag_collection) {
        const agentloop::RagResult records = retrieve_for_collection(
            harness_, config_, knowledge, query, left, {}, "off", cancellation, session_.backend,
            budget, share_used + out.tokens, on_side_call);
        if (records.error.empty() && !records.prefix.empty()) {
            out.prefix.insert(out.prefix.end(), records.prefix.begin(), records.prefix.end());
            out.decisions = static_cast<int>(records.chunks);
            out.tokens += records.tokens;
        }
    }
    return out;
}

void ChatRecall::after_turn() {
    if (!config_.memory.recall || !recall_due(session_)) {
        return;
    }
    const fs::path marker = recall_marker(session_.chat_id);
    if (marker_owner(marker) == platform::current_process_id()) {
        return;
    }
    // Owner-only by the code that writes it (63g): the folders made 0700,
    // the marker 0600 before its first byte. Best-effort, as before.
    try {
        harness::write_file_atomically(
            marker, std::to_string(platform::current_process_id()) + "\n", /*private_mode=*/true);
    } catch (const std::exception&) {
        return;
    }
}

void ChatRecall::make_private() {
    session_.private_chat = true;
    forget_recall(session_.chat_id);
}

std::string ChatRecall::finish(const harness::CancellationToken& cancellation) {
    // Only a chat this run changed: one resumed and left as it was keeps the
    // summary it has.
    if (!config_.memory.recall || !recall_due(session_) ||
        marker_owner(recall_marker(session_.chat_id)) != platform::current_process_id()) {
        return {};
    }
    return summarise_for_recall(harness_, config_, session_, cancellation);
}

std::vector<std::string> ChatRecall::catch_up(const harness::CancellationToken& cancellation,
                                              std::size_t limit) {
    std::vector<std::string> said;
    if (!config_.memory.recall) {
        return said;
    }
    std::error_code code;
    std::vector<fs::path> markers;
    for (fs::directory_iterator it{pending_dir(), code}, end; !code && it != end;
         it.increment(code)) {
        if (it->is_regular_file(code)) {
            markers.push_back(it->path());
        }
    }
    for (const fs::path& marker : markers) {
        if (said.size() >= limit) {
            break;
        }
        const std::string chat_id = marker.filename().string();
        const long owner = marker_owner(marker);
        // An open chat is never summarised: this one, or one whose process
        // is still running.
        if (chat_id == session_.chat_id || (owner > 0 && owner != platform::current_process_id() &&
                                            platform::process_running(owner))) {
            continue;
        }
        std::optional<logger::Session> chat;
        try {
            chat = logger::load(chat_id, logger::KnownDependencies{}).session;
        } catch (const std::exception&) {
            chat.reset();
        }
        if (!chat.has_value() || !recall_due(*chat)) {
            fs::remove(marker, code);
            continue;
        }
        // Nothing to say for a chat deleted while it was summarised (57a).
        if (const std::string line = summarise_for_recall(harness_, config_, *chat, cancellation);
            !line.empty()) {
            said.push_back(line + " (" + chat_id + ", left by a chat that did not finish)");
        }
    }
    return said;
}

}  // namespace apogee::commands
