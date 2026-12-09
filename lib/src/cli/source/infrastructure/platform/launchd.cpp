#include "platform/launchd.h"

#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "platform/child_process.h"

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace apogee::platform {
namespace {

constexpr std::string_view kRealLaunchctl = "/bin/launchctl";
constexpr std::string_view kSubstituteVariable = "APOGEE_LAUNCHCTL";

/// `text` escaped for an XML string, or throws naming `field` for a control
/// character XML 1.0 cannot hold.
std::string escaped(std::string_view text, std::string_view field) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            case '\'':
                out += "&apos;";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20 && c != '\t' && c != '\n' && c != '\r') {
                    throw std::invalid_argument(std::string{field} +
                                                " holds a control character a property list "
                                                "cannot hold");
                }
                out += c;
        }
    }
    return out;
}

void string_line(std::string& out, std::string_view indent, std::string_view value,
                 std::string_view field) {
    out += std::string{indent} + "<string>" + escaped(value, field) + "</string>\n";
}

void key_line(std::string& out, std::string_view indent, std::string_view key) {
    out += std::string{indent} + "<key>" + escaped(key, "a key") + "</key>\n";
}

// --- a small reader for the XML property lists this file writes -----------

struct Value {
    enum class Kind : std::uint8_t { String, Integer, Boolean, Array, Dict, Other };
    Kind kind = Kind::Other;
    std::string text{};
    bool truth = false;
    std::vector<Value> items{};
    std::vector<std::pair<std::string, Value>> entries{};
};

class Reader {
public:
    explicit Reader(std::string_view xml) : xml_{xml} {}

    std::optional<Value> document() {
        skip_prolog();
        if (!open_tag("plist")) {
            return std::nullopt;
        }
        std::optional<Value> root = value();
        return root;
    }

private:
    void skip_space() {
        while (at_ < xml_.size() && std::isspace(static_cast<unsigned char>(xml_[at_])) != 0) {
            ++at_;
        }
    }

    /// Skips `<?...?>`, `<!...>` and comments.
    void skip_prolog() {
        for (;;) {
            skip_space();
            if (xml_.substr(at_).starts_with("<?")) {
                const std::size_t end = xml_.find("?>", at_);
                at_ = end == std::string_view::npos ? xml_.size() : end + 2;
            } else if (xml_.substr(at_).starts_with("<!--")) {
                const std::size_t end = xml_.find("-->", at_);
                at_ = end == std::string_view::npos ? xml_.size() : end + 3;
            } else if (xml_.substr(at_).starts_with("<!")) {
                const std::size_t end = xml_.find('>', at_);
                at_ = end == std::string_view::npos ? xml_.size() : end + 1;
            } else {
                return;
            }
        }
    }

    /// The next tag's name and whether it closes (`</x>`) or is empty
    /// (`<x/>`), without consuming it.
    struct Tag {
        std::string name;
        bool closing = false;
        bool empty = false;
        std::size_t end = 0;
    };

    std::optional<Tag> peek_tag() {
        skip_prolog();
        if (at_ >= xml_.size() || xml_[at_] != '<') {
            return std::nullopt;
        }
        const std::size_t close = xml_.find('>', at_);
        if (close == std::string_view::npos) {
            return std::nullopt;
        }
        std::string_view inside = xml_.substr(at_ + 1, close - at_ - 1);
        Tag tag;
        tag.end = close + 1;
        if (inside.starts_with('/')) {
            tag.closing = true;
            inside.remove_prefix(1);
        }
        if (inside.ends_with('/')) {
            tag.empty = true;
            inside.remove_suffix(1);
        }
        const std::size_t space = inside.find_first_of(" \t\r\n");
        tag.name = std::string{inside.substr(0, space)};
        return tag;
    }

    bool open_tag(std::string_view name) {
        const std::optional<Tag> tag = peek_tag();
        if (!tag || tag->closing || tag->name != name) {
            return false;
        }
        at_ = tag->end;
        return true;
    }

    bool close_tag(std::string_view name) {
        const std::optional<Tag> tag = peek_tag();
        if (!tag || !tag->closing || tag->name != name) {
            return false;
        }
        at_ = tag->end;
        return true;
    }

    /// Text up to the next `<`, its entities decoded.
    std::optional<std::string> text_until(std::string_view name) {
        const std::size_t end = xml_.find('<', at_);
        if (end == std::string_view::npos) {
            return std::nullopt;
        }
        std::string out = decoded(xml_.substr(at_, end - at_));
        at_ = end;
        if (!close_tag(name)) {
            return std::nullopt;
        }
        return out;
    }

    static std::string decoded(std::string_view raw) {
        std::string out;
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] != '&') {
                out += raw[i];
                continue;
            }
            const std::size_t semi = raw.find(';', i);
            if (semi == std::string_view::npos) {
                out += raw[i];
                continue;
            }
            const std::string_view entity = raw.substr(i + 1, semi - i - 1);
            if (entity == "amp") {
                out += '&';
            } else if (entity == "lt") {
                out += '<';
            } else if (entity == "gt") {
                out += '>';
            } else if (entity == "quot") {
                out += '"';
            } else if (entity == "apos") {
                out += '\'';
            } else if (entity.starts_with('#')) {
                unsigned long code = 0;
                const bool hex = entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X');
                const std::string_view digits = entity.substr(hex ? 2 : 1);
                const auto [ptr, error] = std::from_chars(
                    digits.data(), digits.data() + digits.size(), code, hex ? 16 : 10);
                if (error != std::errc{} || ptr != digits.data() + digits.size()) {
                    out += raw.substr(i, semi - i + 1);
                } else {
                    encode_utf8(out, code);
                }
            } else {
                out += raw.substr(i, semi - i + 1);
            }
            i = semi;
        }
        return out;
    }

    static void encode_utf8(std::string& out, unsigned long code) {
        if (code < 0x80) {
            out += static_cast<char>(code);
        } else if (code < 0x800) {
            out += static_cast<char>(0xC0 | (code >> 6));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            out += static_cast<char>(0xE0 | (code >> 12));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (code >> 18));
            out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code & 0x3F));
        }
    }

    std::optional<Value> value() {
        const std::optional<Tag> tag = peek_tag();
        if (!tag || tag->closing) {
            return std::nullopt;
        }
        at_ = tag->end;
        Value out;
        if (tag->name == "true" || tag->name == "false") {
            out.kind = Value::Kind::Boolean;
            out.truth = tag->name == "true";
            if (!tag->empty && !close_tag(tag->name)) {
                return std::nullopt;
            }
            return out;
        }
        if (tag->empty) {
            out.kind = tag->name == "string"  ? Value::Kind::String
                       : tag->name == "array" ? Value::Kind::Array
                       : tag->name == "dict"  ? Value::Kind::Dict
                                              : Value::Kind::Other;
            return out;
        }
        if (tag->name == "string" || tag->name == "integer" || tag->name == "real" ||
            tag->name == "date" || tag->name == "data") {
            std::optional<std::string> text = text_until(tag->name);
            if (!text) {
                return std::nullopt;
            }
            out.kind = tag->name == "string"    ? Value::Kind::String
                       : tag->name == "integer" ? Value::Kind::Integer
                                                : Value::Kind::Other;
            out.text = std::move(*text);
            return out;
        }
        if (tag->name == "array") {
            out.kind = Value::Kind::Array;
            while (!close_tag("array")) {
                std::optional<Value> item = value();
                if (!item) {
                    return std::nullopt;
                }
                out.items.push_back(std::move(*item));
            }
            return out;
        }
        if (tag->name == "dict") {
            out.kind = Value::Kind::Dict;
            while (!close_tag("dict")) {
                if (!open_tag("key")) {
                    return std::nullopt;
                }
                std::optional<std::string> key = text_until("key");
                if (!key) {
                    return std::nullopt;
                }
                std::optional<Value> item = value();
                if (!item) {
                    return std::nullopt;
                }
                out.entries.emplace_back(std::move(*key), std::move(*item));
            }
            return out;
        }
        return std::nullopt;
    }

    std::string_view xml_;
    std::size_t at_ = 0;
};

std::string trimmed(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1);
    }
    return std::string{text};
}

template <typename T>
std::optional<T> number(std::string_view text) {
    T value{};
    const std::string clean = trimmed(text);
    const auto [ptr, error] = std::from_chars(clean.data(), clean.data() + clean.size(), value);
    if (error != std::errc{} || ptr != clean.data() + clean.size()) {
        return std::nullopt;
    }
    return value;
}

}  // namespace

bool launchd_supported() noexcept {
#if defined(__APPLE__)
    return true;
#else
    return false;
#endif
}

std::string render_plist(const LaunchAgent& agent) {
    std::string out =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n"
        "<dict>\n";
    key_line(out, "\t", "Label");
    string_line(out, "\t", agent.label, "Label");
    key_line(out, "\t", "ProgramArguments");
    out += "\t<array>\n";
    for (const std::string& argument : agent.program_arguments) {
        string_line(out, "\t\t", argument, "ProgramArguments");
    }
    out += "\t</array>\n";
    key_line(out, "\t", "EnvironmentVariables");
    out += "\t<dict>\n";
    for (const auto& [name, value] : agent.environment) {
        key_line(out, "\t\t", name);
        string_line(out, "\t\t", value, name);
    }
    out += "\t</dict>\n";
    key_line(out, "\t", "WorkingDirectory");
    string_line(out, "\t", agent.working_directory.string(), "WorkingDirectory");
    key_line(out, "\t", "StandardOutPath");
    string_line(out, "\t", agent.log_path.string(), "StandardOutPath");
    key_line(out, "\t", "StandardErrorPath");
    string_line(out, "\t", agent.log_path.string(), "StandardErrorPath");
    key_line(out, "\t", "RunAtLoad");
    out += "\t<true/>\n";
    key_line(out, "\t", "KeepAlive");
    out += "\t<dict>\n";
    key_line(out, "\t\t", "SuccessfulExit");
    out += "\t\t<false/>\n";
    out += "\t</dict>\n";
    key_line(out, "\t", "ThrottleInterval");
    out += "\t<integer>10</integer>\n";
    key_line(out, "\t", "ProcessType");
    string_line(out, "\t", "Interactive", "ProcessType");
    if (!agent.associated_bundle.empty()) {
        key_line(out, "\t", "AssociatedBundleIdentifiers");
        out += "\t<array>\n";
        string_line(out, "\t\t", agent.associated_bundle, "AssociatedBundleIdentifiers");
        out += "\t</array>\n";
    }
    out += "</dict>\n</plist>\n";
    return out;
}

std::optional<LaunchAgent> read_plist(std::string_view xml) {
    Reader reader{xml};
    const std::optional<Value> root = reader.document();
    if (!root || root->kind != Value::Kind::Dict) {
        return std::nullopt;
    }
    LaunchAgent agent;
    bool labelled = false;
    for (const auto& [key, value] : root->entries) {
        if (key == "Label" && value.kind == Value::Kind::String) {
            agent.label = value.text;
            labelled = true;
        } else if (key == "ProgramArguments" && value.kind == Value::Kind::Array) {
            for (const Value& item : value.items) {
                if (item.kind == Value::Kind::String) {
                    agent.program_arguments.push_back(item.text);
                }
            }
        } else if (key == "EnvironmentVariables" && value.kind == Value::Kind::Dict) {
            for (const auto& [name, entry] : value.entries) {
                if (entry.kind == Value::Kind::String) {
                    agent.environment.emplace_back(name, entry.text);
                }
            }
        } else if (key == "WorkingDirectory" && value.kind == Value::Kind::String) {
            agent.working_directory = value.text;
        } else if ((key == "StandardErrorPath" ||
                    (key == "StandardOutPath" && agent.log_path.empty())) &&
                   value.kind == Value::Kind::String) {
            agent.log_path = value.text;
        } else if (key == "AssociatedBundleIdentifiers" && value.kind == Value::Kind::Array &&
                   !value.items.empty() && value.items.front().kind == Value::Kind::String) {
            agent.associated_bundle = value.items.front().text;
        }
    }
    if (!labelled) {
        return std::nullopt;
    }
    return agent;
}

std::string LaunchControl::target(std::string_view label) const {
    return domain() + "/" + std::string{label};
}

LaunchResult LaunchControl::bootstrap(const std::filesystem::path& plist) {
    return run({"bootstrap", domain(), plist.string()});
}

LaunchResult LaunchControl::bootout(std::string_view label) {
    return run({"bootout", target(label)});
}

LaunchResult LaunchControl::enable(std::string_view label) {
    return run({"enable", target(label)});
}

LaunchResult LaunchControl::disable(std::string_view label) {
    return run({"disable", target(label)});
}

LaunchResult LaunchControl::kickstart(std::string_view label, bool kill) {
    if (kill) {
        return run({"kickstart", "-k", target(label)});
    }
    return run({"kickstart", target(label)});
}

LaunchResult LaunchControl::print(std::string_view label) {
    return run({"print", target(label)});
}

LaunchResult LaunchControl::print_disabled() {
    return run({"print-disabled", domain()});
}

std::string launchctl_program() {
    if (const char* substitute = std::getenv(std::string{kSubstituteVariable}.c_str());
        substitute != nullptr && *substitute != '\0') {
        return substitute;
    }
    return std::string{kRealLaunchctl};
}

std::string user_domain() {
#if defined(_WIN32)
    return "gui/0";
#else
    return "gui/" + std::to_string(static_cast<unsigned long>(getuid()));
#endif
}

LaunchResult LaunchctlRunner::run(const std::vector<std::string>& arguments) {
    ChildCommand command;
    command.program = program_;
    command.arguments = arguments;
    CapturedLimits limits;
    limits.timeout = std::chrono::seconds{30};
    limits.max_output = std::uint64_t{4} * 1024 * 1024;
    CapturedRun captured = run_captured(command, limits);
    LaunchResult out;
    out.out = std::move(captured.out);
    if (captured.status.has_value()) {
        out.ran = true;
        out.status = *captured.status;
        if (out.status != 0) {
            out.error = trimmed(captured.tail);
            if (out.error.empty()) {
                out.error = trimmed(out.out);
            }
            if (out.error.empty()) {
                out.error = captured.error;
            }
        }
    } else {
        out.error = captured.error.empty() ? "launchctl did not finish" : captured.error;
    }
    return out;
}

LaunchState parse_print(std::string_view text) {
    LaunchState state;
    bool state_seen = false;
    bool pid_seen = false;
    bool exit_seen = false;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const std::size_t equals = line.find(" = ");
        if (equals == std::string_view::npos) {
            continue;
        }
        const std::string key = trimmed(line.substr(0, equals));
        const std::string value = trimmed(line.substr(equals + 3));
        if (key == "state" && !state_seen) {
            state_seen = true;
            state.state = value;
        } else if (key == "pid" && !pid_seen) {
            pid_seen = true;
            state.pid = number<long>(value);
        } else if (key == "last exit code" && !exit_seen) {
            exit_seen = true;
            state.last_exit = number<int>(value);
        }
    }
    return state;
}

bool parse_disabled(std::string_view text, std::string_view label) {
    const std::string quoted = "\"" + std::string{label} + "\"";
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        const std::string line = trimmed(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (!line.starts_with(quoted)) {
            continue;
        }
        const std::size_t arrow = line.find("=>");
        if (arrow == std::string::npos) {
            continue;
        }
        const std::string value = trimmed(std::string_view{line}.substr(arrow + 2));
        return value == "disabled" || value == "true";
    }
    return false;
}

}  // namespace apogee::platform
