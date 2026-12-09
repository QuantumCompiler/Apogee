#include "httpserver/session.h"

#include <nlohmann/json.hpp>

#include <ctime>
#include <iomanip>
#include <sstream>
#include <utility>
#include <vector>

#include "contracts/layout.h"
#include "logger/operational.h"
#include "secrets/people.h"

namespace apogee::httpserver {

std::string format_utc(std::chrono::system_clock::time_point when) {
    const std::time_t as_time = std::chrono::system_clock::to_time_t(when);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &as_time);
#else
    gmtime_r(&as_time, &utc);
#endif
    std::ostringstream out;
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return out.str();
}

SessionStore::SessionStore(Clock clock, events::Bus* bus)
    : clock_{clock ? std::move(clock) : [] { return std::chrono::system_clock::now(); }},
      bus_{bus != nullptr ? bus : &events::default_bus()} {}

void SessionStore::add_minter(nlohmann::json& data, std::string_view id) const {
    if (const auto it = minters_.find(id); it != minters_.end()) {
        data["caller"] = caller_json(it->second);
    }
}

std::string SessionStore::create(const std::string& backend, const logger::InferenceParams& params,
                                 std::string owner, CallerView minter, bool kept) {
    logger::Session session;
    // A guest's (63a): never written, never recalled, never captured.
    session.never_written = !kept;
    session.chat_id = logger::new_chat_id();
    session.backend = backend;
    session.params = params;
    // Whose it is (63b): a member's session is stamped with their person and
    // saved in their own folder, made private before its first byte. The
    // owner's and an anonymous caller's (59f's bucket) stay at the root with
    // no person, as every session before.
    if (minter.person.starts_with(secrets::kPersonIdPrefix)) {
        session.person = minter.person;
        if (kept) {
            if (const harness::SeedResult seeded = harness::seed_person(session.person);
                !seeded.ok()) {
                logger::log(logger::Level::Warn, "serve", seeded.error);
            }
        }
    }
    if (!params.system_prompt.empty()) {
        session.messages.push_back(harness::ChatMessage::system(params.system_prompt));
    }
    // Persisted at birth, so the id handed to the client already names a
    // file: a served session is a resource from its creation, its empty
    // transcript a legitimate one -- unlike `apogee chat`'s, which is written
    // once it has a turn (M28), its id already told to its driver.
    logger::save(session);

    const std::string id = session.chat_id;
    nlohmann::json data{{"session_id", id}, {"model", backend}};
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        live_[id] = Live{std::move(session), clock_()};
        if (!owner.empty()) {
            owners_[id] = std::move(owner);
        }
        if (!minter.empty()) {
            minters_[id] = std::move(minter);
        }
        add_minter(data, id);
    }
    bus_->publish(events::Event{std::string{events::kSessionCreated}, {}, std::move(data)});
    return id;
}

std::string SessionStore::person(std::string_view id) const {
    const std::lock_guard<std::mutex> lock{mutex_};
    const auto it = minters_.find(id);
    return it == minters_.end() ? std::string{} : it->second.person;
}

std::string SessionStore::owner(std::string_view id) const {
    const std::lock_guard<std::mutex> lock{mutex_};
    const auto it = owners_.find(id);
    return it == owners_.end() ? std::string{} : it->second;
}

std::optional<logger::Session> SessionStore::get(std::string_view id) const {
    const std::lock_guard<std::mutex> lock{mutex_};
    const auto it = live_.find(id);
    if (it == live_.end()) {
        return std::nullopt;
    }
    return it->second.session;
}

void SessionStore::commit(const logger::Session& session) {
    // Persist after EVERY turn, before touching the live set: a crash between
    // the two leaves the transcript complete on disk, which is the property
    // that matters. The same rule `apogee chat` follows, for the same reason
    // -- and the same store: a rename made outside meanwhile is kept, and a
    // chat deleted outside stays deleted (55b), as the copy kept here says.
    logger::Session saved = session;
    if (logger::save(saved) == logger::Saved::Deleted) {
        logger::log(logger::Level::Warn, "serve",
                    "session " + saved.chat_id +
                        " was deleted while it was served -- nothing more of it is saved");
    }

    const std::string id = saved.chat_id;
    const std::lock_guard<std::mutex> lock{mutex_};
    live_[id] = Live{std::move(saved), clock_()};
}

bool SessionStore::erase(std::string_view id) {
    nlohmann::json data;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        const auto it = live_.find(id);
        if (it == live_.end()) {
            return false;
        }
        data = nlohmann::json{{"session_id", it->first},
                              {"model", it->second.session.backend},
                              {"turns", it->second.session.turns},
                              {"reason", "deleted"}};
        add_minter(data, id);
        live_.erase(it);
        owners_.erase(std::string{id});
        minters_.erase(std::string{id});
    }
    bus_->publish(events::Event{std::string{events::kSessionEvicted}, {}, std::move(data)});
    if (ended_) {
        ended_(std::string{id});
    }
    return true;
}

std::vector<SessionSummary> SessionStore::list() const {
    const std::lock_guard<std::mutex> lock{mutex_};
    std::vector<SessionSummary> out;
    out.reserve(live_.size());
    for (const auto& [id, live] : live_) {
        SessionSummary summary;
        summary.id = id;
        summary.backend = live.session.backend;
        summary.turns = live.session.turns;
        summary.last_active = live.last_active;
        if (const auto owner = owners_.find(id); owner != owners_.end()) {
            summary.owner = owner->second;
        }
        if (const auto minter = minters_.find(id); minter != minters_.end()) {
            summary.person = minter->second.person;
        }
        out.push_back(std::move(summary));
    }
    return out;
}

std::size_t SessionStore::evict_idle(std::chrono::minutes ttl) {
    if (ttl.count() <= 0) {
        return 0;
    }
    const auto now = clock_();
    std::vector<nlohmann::json> evicted_data;
    {
        const std::lock_guard<std::mutex> lock{mutex_};
        for (auto it = live_.begin(); it != live_.end();) {
            if (now - it->second.last_active > ttl) {
                nlohmann::json data{{"session_id", it->first},
                                    {"model", it->second.session.backend},
                                    {"turns", it->second.session.turns},
                                    {"reason", "ttl"}};
                add_minter(data, it->first);
                evicted_data.push_back(std::move(data));
                it = live_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (nlohmann::json& data : evicted_data) {
        const std::string id = data.at("session_id").get<std::string>();
        bus_->publish(events::Event{std::string{events::kSessionEvicted}, {}, std::move(data)});
        if (ended_) {
            ended_(id);
        }
    }
    return evicted_data.size();
}

std::size_t SessionStore::size() const {
    const std::lock_guard<std::mutex> lock{mutex_};
    return live_.size();
}

}  // namespace apogee::httpserver
