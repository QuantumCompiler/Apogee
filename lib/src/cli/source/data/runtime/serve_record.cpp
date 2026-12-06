#include "runtime/serve_record.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include "contracts/config_edit.h"
#include "contracts/layout.h"
#include "platform/platform.h"

namespace apogee::runtime {
namespace {

std::string text_of(const nlohmann::json& document, std::string_view key) {
    const auto found = document.find(key);
    return found != document.end() && found->is_string() ? found->get<std::string>()
                                                         : std::string{};
}

/// The pid a record's file is named by, or 0.
long pid_of_name(const std::filesystem::path& file) {
    const std::string stem = file.stem().string();
    long pid = 0;
    const auto [end, code] = std::from_chars(stem.data(), stem.data() + stem.size(), pid);
    return code == std::errc{} && end == stem.data() + stem.size() ? pid : 0;
}

/// Makes the records directory `0700` when absent (`check --fix` narrows one
/// left wider). Throws std::runtime_error naming the directory.
void ensure_private_dir(const std::filesystem::path& dir) {
    std::error_code code;
    std::filesystem::create_directories(dir.parent_path(), code);
    bool exists = false;
    if (!platform::create_private_directory(dir, exists) && !exists) {
        throw std::runtime_error("could not make " + dir.string());
    }
    if (!std::filesystem::is_directory(dir, code)) {
        throw std::runtime_error(dir.string() + " is not a directory");
    }
}

}  // namespace

nlohmann::json to_json(const ServeRecord& record) {
    nlohmann::json address{{"scheme", record.address.scheme},
                           {"host", record.address.host},
                           {"port", record.address.port},
                           {"url", record.address.url},
                           {"loopback", record.address.loopback}};
    if (!record.address.pin.empty()) {
        address["pin"] = record.address.pin;
    }
    return nlohmann::json{
        {"schema", record.schema},
        {"pid", record.pid},
        {"instance", record.instance},
        {"version", record.version},
        {"channel", record.channel},
        {"started", record.started},
        {"address", std::move(address)},
        {"admin", {{"url", record.admin.url}, {"token_file", record.admin.token_file}}},
        {"config", record.config},
        {"flags", record.flags.is_object() ? record.flags : nlohmann::json::object()},
        {"backends", {{"served", record.served}, {"default", record.default_backend}}},
        {"snapshot", record.snapshot},
        {"last_reload", record.last_reload.is_object() ? record.last_reload : nlohmann::json()},
        {"hangup_reloads", record.hangup_reloads},
        {"managed_by",
         record.managed_by.empty() ? nlohmann::json() : nlohmann::json(record.managed_by)}};
}

ServeRecord record_from_json(const nlohmann::json& document) {
    if (!document.is_object()) {
        throw std::invalid_argument("not a JSON object");
    }
    ServeRecord record;
    const auto schema = document.find("schema");
    if (schema == document.end() || !schema->is_number_integer()) {
        throw std::invalid_argument("no schema");
    }
    record.schema = schema->get<int>();
    const auto pid = document.find("pid");
    if (pid == document.end() || !pid->is_number_integer() || pid->get<long>() <= 0) {
        throw std::invalid_argument("no pid");
    }
    record.pid = pid->get<long>();
    record.instance = text_of(document, "instance");
    if (record.instance.empty()) {
        throw std::invalid_argument("no instance id");
    }
    record.version = text_of(document, "version");
    record.channel = text_of(document, "channel");
    record.started = text_of(document, "started");
    const auto address = document.find("address");
    if (address == document.end() || !address->is_object()) {
        throw std::invalid_argument("no address");
    }
    record.address.scheme = text_of(*address, "scheme");
    record.address.host = text_of(*address, "host");
    record.address.url = text_of(*address, "url");
    record.address.pin = text_of(*address, "pin");
    if (const auto port = address->find("port");
        port != address->end() && port->is_number_integer()) {
        record.address.port = port->get<int>();
    }
    if (const auto loopback = address->find("loopback");
        loopback != address->end() && loopback->is_boolean()) {
        record.address.loopback = loopback->get<bool>();
    }
    if (record.address.url.empty() || record.address.port <= 0) {
        throw std::invalid_argument("no address url or port");
    }
    if (const auto admin = document.find("admin"); admin != document.end() && admin->is_object()) {
        record.admin.url = text_of(*admin, "url");
        record.admin.token_file = text_of(*admin, "token_file");
    }
    record.config = text_of(document, "config");
    if (const auto flags = document.find("flags"); flags != document.end() && flags->is_object()) {
        record.flags = *flags;
    }
    if (const auto backends = document.find("backends");
        backends != document.end() && backends->is_object()) {
        if (const auto served = backends->find("served");
            served != backends->end() && served->is_array()) {
            for (const nlohmann::json& name : *served) {
                if (name.is_string()) {
                    record.served.push_back(name.get<std::string>());
                }
            }
        }
        record.default_backend = text_of(*backends, "default");
    }
    record.snapshot = text_of(document, "snapshot");
    if (const auto last = document.find("last_reload");
        last != document.end() && last->is_object()) {
        record.last_reload = *last;
    }
    if (const auto hangup = document.find("hangup_reloads");
        hangup != document.end() && hangup->is_boolean()) {
        record.hangup_reloads = hangup->get<bool>();
    }
    record.managed_by = text_of(document, "managed_by");
    return record;
}

std::filesystem::path records_dir(const std::filesystem::path& config_path) {
    return config_path.parent_path() / std::string{kServersDirName};
}

std::filesystem::path record_path(const std::filesystem::path& config_path, long pid) {
    return records_dir(config_path) / (std::to_string(pid) + ".json");
}

std::string new_instance_id() {
    std::random_device device;
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    for (int i = 0; i < 4; ++i) {
        out << std::setw(8) << device();
    }
    return out.str();
}

std::filesystem::path write_record(const std::filesystem::path& config_path,
                                   const ServeRecord& record) {
    const std::filesystem::path dir = records_dir(config_path);
    ensure_private_dir(dir);
    const std::filesystem::path path = record_path(config_path, record.pid);
    try {
        harness::write_file_atomically(path, to_json(record).dump(2) + "\n",
                                       /*private_mode=*/true);
    } catch (const std::exception& e) {
        throw std::runtime_error("could not write " + path.string() + ": " + e.what());
    }
    return path;
}

bool remove_record(const std::filesystem::path& path) noexcept {
    std::error_code code;
    std::filesystem::remove(path, code);
    return !code;
}

RecordsRead read_records(const std::filesystem::path& config_path) {
    RecordsRead out;
    const std::filesystem::path dir = records_dir(config_path);
    std::error_code code;
    if (!std::filesystem::exists(dir, code)) {
        return out;
    }
    std::vector<std::filesystem::path> files;
    std::filesystem::directory_iterator it{dir, code};
    if (code) {
        out.error = "cannot read " + dir.string() + ": " + code.message();
        return out;
    }
    for (const std::filesystem::directory_iterator end; it != end; it.increment(code)) {
        if (code) {
            out.error = "cannot read " + dir.string() + ": " + code.message();
            return out;
        }
        const std::filesystem::path& file = it->path();
        if (file.extension() == ".json" &&
            file.filename().string().find(harness::kAtomicTempInfix) == std::string::npos) {
            files.push_back(file);
        }
    }
    std::ranges::sort(files, [](const std::filesystem::path& a, const std::filesystem::path& b) {
        const long left = pid_of_name(a);
        const long right = pid_of_name(b);
        return left != right ? left < right : a.filename() < b.filename();
    });
    for (const std::filesystem::path& file : files) {
        const std::string name = file.filename().string();
        std::ifstream in{file, std::ios::binary};
        if (!in) {
            out.unreadable.push_back({.file = name, .reason = "cannot be read"});
            continue;
        }
        std::ostringstream text;
        text << in.rdbuf();
        const nlohmann::json document =
            nlohmann::json::parse(text.str(), nullptr, /*allow_exceptions=*/false);
        if (document.is_discarded()) {
            out.unreadable.push_back({.file = name, .reason = "is not JSON"});
            continue;
        }
        try {
            out.records.push_back({.record = record_from_json(document), .file = file});
        } catch (const std::exception& e) {
            out.unreadable.push_back(
                {.file = name, .reason = std::string{"is not a record: "} + e.what()});
        }
    }
    return out;
}

ProcessProbe running_processes() {
    return [](long pid) { return platform::process_running(pid); };
}

bool is_stale(const ServeRecord& record, const ProcessProbe& running) {
    return !running(record.pid);
}

std::vector<std::filesystem::path> sweep_stale(const std::filesystem::path& config_path,
                                               const ProcessProbe& running) {
    std::vector<std::filesystem::path> removed;
    for (const RecordsRead::Entry& entry : read_records(config_path).records) {
        if (is_stale(entry.record, running) && remove_record(entry.file)) {
            removed.push_back(entry.file);
        }
    }
    return removed;
}

ScopedServeRecord::~ScopedServeRecord() {
    (void)remove_record(path_);
}

}  // namespace apogee::runtime
