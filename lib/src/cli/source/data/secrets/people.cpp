#include "secrets/people.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/utf8.h"
#include "platform/file_lock.h"

namespace apogee::secrets {

struct PeopleRegistry::State {
    std::vector<Person> people;
    /// Ids once held, never minted again.
    std::vector<std::string> retired;
    std::string owner_name;
    bool exists = false;
    bool ok = true;
    std::string warning;
    std::filesystem::file_time_type written{};
    std::uintmax_t size = 0;
};

namespace {

constexpr std::chrono::milliseconds kLockWait{10000};
constexpr std::size_t kIdHexDigits = 16;

std::string lower_ascii(std::string_view text) {
    std::string out{text};
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool same_name(std::string_view lhs, std::string_view rhs) {
    return lower_ascii(lhs) == lower_ascii(rhs);
}

std::string utc_text(std::chrono::system_clock::time_point when) {
    const std::time_t time = std::chrono::system_clock::to_time_t(when);
    std::tm utc{};
#if defined(_WIN32)
    gmtime_s(&utc, &time);
#else
    gmtime_r(&time, &utc);
#endif
    std::ostringstream out;
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
    return out.str();
}

/// `p_` and 16 random hex characters. Not a secret -- an id records name a
/// person by -- so the standard generator serves.
std::string random_person_id() {
    static std::mutex mutex;
    static std::mt19937_64 generator{std::random_device{}()};
    const std::lock_guard lock{mutex};
    constexpr std::string_view kHex = "0123456789abcdef";
    std::string out{kPersonIdPrefix};
    for (std::size_t i = 0; i < kIdHexDigits; ++i) {
        out += kHex[static_cast<std::size_t>(generator() % kHex.size())];
    }
    return out;
}

std::string new_person_id(const PeopleRegistry::State& state) {
    for (;;) {
        std::string id = random_person_id();
        const bool held = std::any_of(state.people.begin(), state.people.end(),
                                      [&](const Person& p) { return p.id == id; });
        const bool retired =
            std::find(state.retired.begin(), state.retired.end(), id) != state.retired.end();
        if (!held && !retired) {
            return id;
        }
    }
}

std::mutex& observer_mutex() {
    static std::mutex mutex;
    return mutex;
}

PeopleObserver& observer_slot() {
    static PeopleObserver observer;
    return observer;
}

void tell(const PeopleChange& change) noexcept {
    try {
        PeopleObserver observer;
        {
            const std::lock_guard lock{observer_mutex()};
            observer = observer_slot();
        }
        if (observer) {
            observer(change);
        }
    } catch (...) {  // NOLINT(bugprone-empty-catch): watching a write never fails it
    }
}

std::unique_ptr<PeopleRegistry::State> read_state(const std::filesystem::path& path) {
    auto state = std::make_unique<PeopleRegistry::State>();
    std::error_code code;
    if (!std::filesystem::exists(path, code)) {
        return state;
    }
    state->exists = true;
    state->written = std::filesystem::last_write_time(path, code);
    state->size = std::filesystem::file_size(path, code);
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        state->ok = false;
        state->warning = "the people registry at " + path.string() + " could not be read";
        return state;
    }
    std::stringstream buffer;
    buffer << in.rdbuf();
    const nlohmann::json root = nlohmann::json::parse(buffer.str(), nullptr, false);
    const auto people = root.is_object() ? root.find("people") : root.end();
    if (root.is_discarded() || !root.is_object() || people == root.end() || !people->is_array()) {
        state->ok = false;
        state->warning = "the people registry at " + path.string() +
                         " is not the expected JSON; treating it as holding no members -- every "
                         "member's device and app is refused, and nothing is overwritten until "
                         "it is repaired or removed";
        return state;
    }
    const auto version_field = root.find("version");
    const int version = version_field != root.end() && version_field->is_number_integer()
                            ? version_field->get<int>()
                            : 1;
    for (const nlohmann::json& entry : *people) {
        if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string() ||
            !entry.contains("name") || !entry["name"].is_string()) {
            continue;
        }
        Person person;
        person.id = entry["id"].get<std::string>();
        person.name = entry["name"].get<std::string>();
        person.preset = entry.value("preset", std::string{kPresetFamily});
        person.edited = entry.value("edited", false);
        person.access = app_scope_from_json(entry.value("access", nlohmann::json::object()));
        person.keeps = entry.value("keeps", true);
        person.added_at = entry.value("added_at", std::string{});
        if (const auto cloud = entry.find("cloud"); cloud != entry.end() && cloud->is_array()) {
            for (const nlohmann::json& name : *cloud) {
                if (name.is_string()) {
                    person.allowance.cloud.push_back(name.get<std::string>());
                }
            }
        }
        if (const auto limit = entry.find("limit"); limit != entry.end() && limit->is_object()) {
            AllowanceLimit read;
            read.unit = limit->value("unit", std::string{});
            read.period = limit->value("period", std::string{});
            if (const auto amount = limit->find("amount");
                amount != limit->end() && amount->is_number()) {
                read.amount = amount->get<double>();
            }
            person.allowance.limit = read;
        }
        person.allowance.files_root = entry.value("files_root", std::string{});
        person.notified = entry.value("notified", std::string{});
        person.shell_from_write = entry.value("shell_from_write", false);
        // Written before `shell` was its own class (63c): `write` granted the
        // shell then, so it still does until the owner removes it.
        std::vector<std::string>& tools = person.access.tools;
        if (version < 2 && std::ranges::find(tools, "write") != tools.end() &&
            std::ranges::find(tools, "shell") == tools.end()) {
            tools.emplace_back("shell");
            person.shell_from_write = true;
        }
        state->people.push_back(std::move(person));
    }
    if (const auto retired = root.find("retired"); retired != root.end() && retired->is_array()) {
        for (const nlohmann::json& id : *retired) {
            if (id.is_string()) {
                state->retired.push_back(id.get<std::string>());
            }
        }
    }
    if (const auto owner = root.find("owner_name"); owner != root.end() && owner->is_string()) {
        state->owner_name = owner->get<std::string>();
    }
    return state;
}

void write_state(const std::filesystem::path& path, const PeopleRegistry::State& state) {
    nlohmann::json people = nlohmann::json::array();
    for (const Person& person : state.people) {
        nlohmann::json row{{"id", person.id},
                           {"name", person.name},
                           {"preset", person.preset},
                           {"edited", person.edited},
                           {"access", app_scope_to_json(person.access)},
                           {"keeps", person.keeps},
                           {"added_at", person.added_at}};
        // 63c's fields, each written only when set.
        if (!person.allowance.cloud.empty()) {
            row["cloud"] = person.allowance.cloud;
        }
        if (person.allowance.limit.has_value()) {
            row["limit"] = nlohmann::json{{"unit", person.allowance.limit->unit},
                                          {"amount", person.allowance.limit->amount},
                                          {"period", person.allowance.limit->period}};
        }
        if (!person.allowance.files_root.empty()) {
            row["files_root"] = person.allowance.files_root;
        }
        if (!person.notified.empty()) {
            row["notified"] = person.notified;
        }
        if (person.shell_from_write) {
            row["shell_from_write"] = true;
        }
        people.push_back(std::move(row));
    }
    nlohmann::json root{{"version", kPeopleVersion}, {"people", people}};
    if (!state.retired.empty()) {
        root["retired"] = state.retired;
    }
    if (!state.owner_name.empty()) {
        root["owner_name"] = state.owner_name;
    }
    std::error_code code;
    std::filesystem::create_directories(path.parent_path(), code);
    harness::write_file_atomically(
        path, root.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n",
        /*private_mode=*/true);
}

Person* find_named(PeopleRegistry::State& state, std::string_view name) {
    const std::string cleaned = clean_person_name(name);
    for (Person& person : state.people) {
        if (same_name(person.name, cleaned)) {
            return &person;
        }
    }
    return nullptr;
}

/// Who holds `name` in `state` other than the member `except` (by id): a
/// member's name, or the owner's stored one. Empty when free.
std::string holder_of(const PeopleRegistry::State& state, std::string_view name,
                      std::string_view except) {
    for (const Person& person : state.people) {
        if (person.id != except && same_name(person.name, name)) {
            return person.name;
        }
    }
    if (!except.empty() && !state.owner_name.empty() && same_name(state.owner_name, name)) {
        return state.owner_name;
    }
    return {};
}

}  // namespace

const std::vector<std::string>& preset_names() {
    static const std::vector<std::string> names{
        std::string{kPresetFull}, std::string{kPresetFamily}, std::string{kPresetLimited}};
    return names;
}

PeopleObserver set_people_observer(PeopleObserver observer) {
    const std::lock_guard lock{observer_mutex()};
    PeopleObserver previous = std::move(observer_slot());
    observer_slot() = std::move(observer);
    return previous;
}

std::filesystem::path people_path(const std::filesystem::path& config_path) {
    return config_path.parent_path() / std::string{kPeopleFileName};
}

std::string clean_person_name(std::string_view name) {
    const std::string mended = harness::valid_utf8(name);
    std::string kept;
    for (const char c : mended) {
        const auto byte = static_cast<unsigned char>(c);
        kept += (byte < 0x20U || byte == 0x7FU) ? ' ' : c;
    }
    const std::size_t first = kept.find_first_not_of(' ');
    if (first == std::string::npos) {
        return {};
    }
    kept = kept.substr(first, kept.find_last_not_of(' ') - first + 1);
    if (kept.size() > kPersonNameLimit) {
        std::size_t cut = kPersonNameLimit;
        while (cut > 0 && (static_cast<unsigned char>(kept[cut]) & 0xC0U) == 0x80U) {
            --cut;
        }
        kept.resize(cut);
        while (!kept.empty() && kept.back() == ' ') {
            kept.pop_back();
        }
    }
    return kept;
}

bool is_owner_word(std::string_view word) {
    return same_name(clean_person_name(word), kOwnerWord);
}

PeopleRegistry::PeopleRegistry(std::filesystem::path path, Clock clock)
    : path_{std::move(path)}, clock_{std::move(clock)} {}

PeopleRegistry::~PeopleRegistry() = default;

std::chrono::system_clock::time_point PeopleRegistry::now() const {
    return clock_ ? clock_() : std::chrono::system_clock::now();
}

const PeopleRegistry::State& PeopleRegistry::current() const {
    std::error_code code;
    const bool exists = std::filesystem::exists(path_, code);
    if (state_ != nullptr && state_->exists == exists) {
        if (!exists) {
            return *state_;
        }
        const auto written = std::filesystem::last_write_time(path_, code);
        const auto size = std::filesystem::file_size(path_, code);
        if (!code && written == state_->written && size == state_->size) {
            return *state_;
        }
    }
    state_ = read_state(path_);
    return *state_;
}

template <typename Change>
auto PeopleRegistry::mutate(Change&& change) {
    std::filesystem::path lock_path = path_;
    lock_path += ".lock";
    std::error_code code;
    std::filesystem::create_directories(path_.parent_path(), code);
    platform::FileLock::Refusal refusal;
    const std::optional<platform::FileLock> lock =
        platform::FileLock::acquire(lock_path, kLockWait, refusal);
    if (!lock.has_value()) {
        throw std::runtime_error("cannot lock the people registry at " + path_.string() + " -- " +
                                 refusal.error + "; nothing was changed");
    }
    std::unique_ptr<State> fresh = read_state(path_);
    if (!fresh->ok) {
        // Never clobber a registry that could not be read.
        state_ = std::move(fresh);
        throw std::runtime_error(state_->warning);
    }
    bool write = true;
    auto result = std::forward<Change>(change)(*fresh, write);
    if (write) {
        try {
            write_state(path_, *fresh);
        } catch (const harness::ConfigEditError& e) {
            state_.reset();
            throw std::runtime_error(std::string{"could not write the people registry: "} +
                                     e.what());
        }
    }
    state_.reset();
    return result;
}

std::vector<Person> PeopleRegistry::list() const {
    const std::lock_guard guard{mutex_};
    return current().people;
}

std::optional<Person> PeopleRegistry::by_id(std::string_view id) const {
    const std::lock_guard guard{mutex_};
    for (const Person& person : current().people) {
        if (person.id == id) {
            return person;
        }
    }
    return std::nullopt;
}

std::optional<Person> PeopleRegistry::by_name(std::string_view name) const {
    const std::lock_guard guard{mutex_};
    const std::string cleaned = clean_person_name(name);
    for (const Person& person : current().people) {
        if (same_name(person.name, cleaned)) {
            return person;
        }
    }
    return std::nullopt;
}

std::string PeopleRegistry::owner_name() const {
    const std::lock_guard guard{mutex_};
    const State& state = current();
    return state.owner_name.empty() ? std::string{kOwnerShown} : state.owner_name;
}

bool PeopleRegistry::exists() const {
    const std::lock_guard guard{mutex_};
    return current().exists;
}

bool PeopleRegistry::ok() const {
    const std::lock_guard guard{mutex_};
    return current().ok;
}

std::string PeopleRegistry::warning() const {
    const std::lock_guard guard{mutex_};
    return current().warning;
}

Person PeopleRegistry::add(std::string_view name, std::string_view preset, const AppScope& access,
                           bool keeps, bool edited) {
    const std::lock_guard guard{mutex_};
    const std::string cleaned = clean_person_name(name);
    if (cleaned.empty()) {
        throw std::runtime_error("a person needs a name");
    }
    if (is_owner_word(cleaned)) {
        throw std::runtime_error("'" + cleaned +
                                 "' names the owner -- the owner is never added; give the member "
                                 "another name");
    }
    const std::string stamp = utc_text(now());
    Person added = mutate([&](State& state, bool& /*write*/) {
        if (const std::string holder = holder_of(state, cleaned, "~"); !holder.empty()) {
            throw std::runtime_error("'" + holder + "' is already a person on this server");
        }
        Person person{.id = new_person_id(state),
                      .name = cleaned,
                      .preset = std::string{preset},
                      .edited = edited,
                      .access = access,
                      .keeps = keeps,
                      .added_at = stamp};
        state.people.push_back(person);
        return person;
    });
    tell(PeopleChange{.act = "added", .id = added.id, .names = {added.name}});
    return added;
}

PeopleResult PeopleRegistry::rename(std::string_view from, std::string_view to) {
    const std::lock_guard guard{mutex_};
    const std::string wanted = clean_person_name(to);
    const bool owner = is_owner_word(from);
    PeopleResult result = mutate([&](State& state, bool& write) {
        PeopleResult made;
        if (wanted.empty() || is_owner_word(wanted)) {
            made.outcome = PeopleOutcome::Invalid;
            write = false;
            return made;
        }
        if (owner) {
            made.from = state.owner_name.empty() ? std::string{kOwnerShown} : state.owner_name;
            if (state.owner_name == wanted) {
                made.outcome = PeopleOutcome::Unchanged;
                write = false;
                return made;
            }
            // A member's name only: the owner may re-case their own.
            if (const std::string holder = holder_of(state, wanted, {}); !holder.empty()) {
                made.outcome = PeopleOutcome::Taken;
                made.holder = holder;
                write = false;
                return made;
            }
            state.owner_name = wanted;
            made.outcome = PeopleOutcome::Done;
            made.person.name = wanted;
            return made;
        }
        Person* row = find_named(state, from);
        if (row == nullptr) {
            write = false;
            return made;
        }
        made.from = row->name;
        made.person = *row;
        if (row->name == wanted) {
            made.outcome = PeopleOutcome::Unchanged;
            write = false;
            return made;
        }
        if (const std::string holder = holder_of(state, wanted, row->id); !holder.empty()) {
            made.outcome = PeopleOutcome::Taken;
            made.holder = holder;
            write = false;
            return made;
        }
        row->name = wanted;
        made.person = *row;
        made.outcome = PeopleOutcome::Done;
        return made;
    });
    if (result.outcome == PeopleOutcome::Done) {
        tell(PeopleChange{.act = "renamed",
                          .id = owner ? std::string{kOwnerWord} : result.person.id,
                          .names = {result.from, result.person.name}});
    }
    return result;
}

PeopleResult PeopleRegistry::set_access(std::string_view name, std::string_view preset,
                                        const AppScope& access, bool edited, bool keeps) {
    const std::lock_guard guard{mutex_};
    PeopleResult result = mutate([&](State& state, bool& write) {
        PeopleResult made;
        Person* row = find_named(state, name);
        if (row == nullptr) {
            write = false;
            return made;
        }
        Person next = *row;
        if (!preset.empty()) {
            next.preset = std::string{preset};
        }
        next.access = access;
        next.edited = edited;
        next.keeps = keeps;
        if (std::ranges::find(access.tools, "shell") == access.tools.end()) {
            next.shell_from_write = false;  // the owner took it away
        }
        made.person = next;
        if (next.access == row->access && next.preset == row->preset &&
            next.edited == row->edited && next.keeps == row->keeps) {
            made.outcome = PeopleOutcome::Unchanged;
            write = false;
            return made;
        }
        *row = std::move(next);
        made.outcome = PeopleOutcome::Done;
        return made;
    });
    if (result.outcome == PeopleOutcome::Done) {
        tell(PeopleChange{
            .act = "access changed", .id = result.person.id, .names = {result.person.name}});
    }
    return result;
}

PeopleResult PeopleRegistry::set_allowance(std::string_view name, const Allowance& allowance) {
    const std::lock_guard guard{mutex_};
    PeopleResult result = mutate([&](State& state, bool& write) {
        PeopleResult made;
        Person* row = find_named(state, name);
        if (row == nullptr) {
            write = false;
            return made;
        }
        if (row->allowance == allowance) {
            made.person = *row;
            made.outcome = PeopleOutcome::Unchanged;
            write = false;
            return made;
        }
        // A changed limit or grant starts the period's notice afresh.
        if (row->allowance.limit != allowance.limit || row->allowance.cloud != allowance.cloud) {
            row->notified.clear();
        }
        row->allowance = allowance;
        made.person = *row;
        made.outcome = PeopleOutcome::Done;
        return made;
    });
    if (result.outcome == PeopleOutcome::Done) {
        tell(PeopleChange{
            .act = "allowance changed", .id = result.person.id, .names = {result.person.name}});
    }
    return result;
}

bool PeopleRegistry::mark_notified(std::string_view id, std::string_view period) {
    const std::lock_guard guard{mutex_};
    bool marked = false;
    (void)mutate([&](State& state, bool& write) {
        PeopleResult made;
        for (Person& person : state.people) {
            if (person.id == id) {
                if (person.notified == period) {
                    break;
                }
                person.notified = std::string{period};
                marked = true;
                return made;
            }
        }
        write = false;
        return made;
    });
    return marked;
}

PeopleResult PeopleRegistry::remove(std::string_view name,
                                    const std::function<void(const Person&)>& cascade) {
    const std::lock_guard guard{mutex_};
    PeopleResult result = mutate([&](State& state, bool& write) {
        PeopleResult made;
        const auto row = std::find_if(
            state.people.begin(), state.people.end(),
            [&](const Person& person) { return same_name(person.name, clean_person_name(name)); });
        if (row == state.people.end()) {
            write = false;
            return made;
        }
        made.person = *row;
        // People, then devices: the cascade takes the device registry's lock
        // while this one is held. Should it throw, nothing here is written.
        if (cascade) {
            cascade(*row);
        }
        state.retired.push_back(row->id);
        state.people.erase(row);
        made.outcome = PeopleOutcome::Done;
        return made;
    });
    if (result.outcome == PeopleOutcome::Done) {
        tell(PeopleChange{.act = "removed", .id = result.person.id, .names = {result.person.name}});
    }
    return result;
}

}  // namespace apogee::secrets
