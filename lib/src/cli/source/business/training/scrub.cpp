#include "training/scrub.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace apogee::training {
namespace {

/// One replacement: `length` bytes at `at` become `with`.
struct Replacement {
    std::size_t at = 0;
    std::size_t length = 0;
    std::string with;
};

/// A byte of a word: ASCII letters, digits, `_` and `-`, and every byte of a
/// character beyond ASCII -- so a boundary is never inside a character.
bool word_byte(char c) noexcept {
    const auto byte = static_cast<unsigned char>(c);
    return byte >= 0x80U || std::isalnum(byte) != 0 || c == '_' || c == '-';
}

bool token_byte(char c) noexcept {
    const auto byte = static_cast<unsigned char>(c);
    return std::isalnum(byte) != 0 || c == '_' || c == '-';
}

char lower(char c) noexcept {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

bool iequals(std::string_view a, std::string_view b) noexcept {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
                                              [](char x, char y) { return lower(x) == lower(y); });
}

/// `text` with `replacements` applied: sorted, an overlap kept to the first.
std::string apply(std::string_view text, std::vector<Replacement> replacements, int& applied) {
    std::ranges::sort(replacements,
                      [](const Replacement& a, const Replacement& b) { return a.at < b.at; });
    std::string out;
    out.reserve(text.size());
    std::size_t cursor = 0;
    for (const Replacement& replacement : replacements) {
        if (replacement.at < cursor) {
            continue;
        }
        out.append(text.substr(cursor, replacement.at - cursor));
        out += replacement.with;
        cursor = replacement.at + replacement.length;
        ++applied;
    }
    out.append(text.substr(std::min(cursor, text.size())));
    return out;
}

// ---- the known shapes ------------------------------------------------------

struct KeyPrefix {
    std::string_view prefix;
    /// The fewest bytes after the prefix that make it a key.
    std::size_t body;
};

/// Provider key prefixes, longest first so `sk-ant-` is never read as `sk-`.
constexpr std::array kKeyPrefixes{
    KeyPrefix{"github_pat_", 20}, KeyPrefix{"sk-ant-", 8}, KeyPrefix{"glpat-", 20},
    KeyPrefix{"xoxb-", 10},       KeyPrefix{"xoxp-", 10},  KeyPrefix{"xoxa-", 10},
    KeyPrefix{"xoxr-", 10},       KeyPrefix{"xoxs-", 10},  KeyPrefix{"ghp_", 20},
    KeyPrefix{"gho_", 20},        KeyPrefix{"ghu_", 20},   KeyPrefix{"ghs_", 20},
    KeyPrefix{"ghr_", 20},        KeyPrefix{"AIza", 30},   KeyPrefix{"AKIA", 16},
    KeyPrefix{"apd_", 64},        KeyPrefix{"apa_", 64},   KeyPrefix{"sk-", 16},
    KeyPrefix{"hf_", 30},
};

void provider_keys(std::string_view text, std::vector<Replacement>& out) {
    for (std::size_t at = 0; at < text.size(); ++at) {
        if (at > 0 && token_byte(text[at - 1])) {
            continue;
        }
        for (const KeyPrefix& key : kKeyPrefixes) {
            if (text.substr(at, key.prefix.size()) != key.prefix) {
                continue;
            }
            std::size_t end = at + key.prefix.size();
            while (end < text.size() && token_byte(text[end])) {
                ++end;
            }
            if (end - at - key.prefix.size() >= key.body) {
                out.push_back(Replacement{at, end - at, std::string{kSecretMark}});
                at = end;
            }
            break;
        }
    }
}

void private_key_blocks(std::string_view text, std::vector<Replacement>& out) {
    constexpr std::string_view kBegin = "-----BEGIN ";
    constexpr std::string_view kTail = "PRIVATE KEY-----";
    std::size_t from = 0;
    while (true) {
        const std::size_t begin = text.find(kBegin, from);
        if (begin == std::string_view::npos) {
            return;
        }
        const std::size_t line_end = text.find('\n', begin);
        const std::size_t header_tail = text.find(kTail, begin);
        if (header_tail == std::string_view::npos ||
            (line_end != std::string_view::npos && header_tail > line_end)) {
            from = begin + kBegin.size();
            continue;
        }
        // To the END line's tail, or the end of the text when it has none.
        const std::size_t end_line = text.find("-----END ", header_tail + kTail.size());
        std::size_t end = text.size();
        if (end_line != std::string_view::npos) {
            const std::size_t tail = text.find(kTail, end_line);
            end = tail == std::string_view::npos ? text.size() : tail + kTail.size();
        }
        out.push_back(Replacement{begin, end - begin, std::string{kSecretMark}});
        from = end;
    }
}

bool bearer_byte(char c) noexcept {
    return token_byte(c) || c == '.' || c == '~' || c == '+' || c == '/' || c == '=';
}

void bearer_headers(std::string_view text, std::vector<Replacement>& out) {
    constexpr std::string_view kBearer = "bearer ";
    for (std::size_t at = 0; at + kBearer.size() < text.size(); ++at) {
        if ((at > 0 && token_byte(text[at - 1])) ||
            !iequals(text.substr(at, kBearer.size()), kBearer)) {
            continue;
        }
        const std::size_t start = at + kBearer.size();
        std::size_t end = start;
        while (end < text.size() && bearer_byte(text[end])) {
            ++end;
        }
        if (end - start >= 8) {
            out.push_back(Replacement{start, end - start, std::string{kSecretMark}});
            at = end;
        }
    }
}

/// Whether an identifier names a secret: it ends in key, token, secret,
/// password or passwd, and that ending is the whole name, follows `_`, `-`
/// or `.`, or starts a camel-cased word -- `API_KEY`, `api-token`,
/// `apiKey`, never `monkey`.
bool secret_name(std::string_view name) {
    constexpr std::array<std::string_view, 5> kEndings{"password", "passwd", "secret", "token",
                                                       "key"};
    for (const std::string_view ending : kEndings) {
        if (name.size() < ending.size() ||
            !iequals(name.substr(name.size() - ending.size()), ending)) {
            continue;
        }
        const std::size_t start = name.size() - ending.size();
        if (start == 0) {
            return true;
        }
        const char before = name[start - 1];
        if (before == '_' || before == '-' || before == '.') {
            return true;
        }
        return std::isupper(static_cast<unsigned char>(name[start])) != 0 &&
               std::islower(static_cast<unsigned char>(before)) != 0;
    }
    return false;
}

/// `NAME=value` and `"name": "value"` where the name is a secret's: the
/// value becomes the mark.
void secret_assignments(std::string_view text, std::vector<Replacement>& out) {
    for (std::size_t at = 0; at < text.size(); ++at) {
        const char sign = text[at];
        if (sign != '=' && sign != ':') {
            continue;
        }
        // The name before it: `NAME=`, `NAME = `, `"name":`.
        std::size_t name_end = at;
        while (name_end > 0 && text[name_end - 1] == ' ') {
            --name_end;
        }
        bool quoted = false;
        if (name_end > 0 && text[name_end - 1] == '"') {
            quoted = true;
            --name_end;
        }
        std::size_t name_start = name_end;
        while (name_start > 0 &&
               (token_byte(text[name_start - 1]) || text[name_start - 1] == '.')) {
            --name_start;
        }
        if (name_start == name_end ||
            (quoted && (name_start == 0 || text[name_start - 1] != '"'))) {
            continue;
        }
        if (sign == ':' && !quoted) {
            continue;  // `key: value` prose and YAML are left to the other rules
        }
        if (!secret_name(text.substr(name_start, name_end - name_start))) {
            continue;
        }
        std::size_t start = at + 1;
        while (start < text.size() && text[start] == ' ') {
            ++start;
        }
        if (start < text.size() && (text[start] == '"' || text[start] == '\'')) {
            const char quote = text[start];
            ++start;
            std::size_t end = start;
            while (end < text.size() && text[end] != quote && text[end] != '\n') {
                end += text[end] == '\\' && end + 1 < text.size() ? std::size_t{2} : std::size_t{1};
            }
            end = std::min(end, text.size());
            if (end > start && text.substr(start, end - start) != kSecretMark) {
                out.push_back(Replacement{start, end - start, std::string{kSecretMark}});
            }
            at = end;
            continue;
        }
        if (quoted) {
            continue;  // a JSON number, object or literal is no secret
        }
        std::size_t end = start;
        while (end < text.size() && std::isspace(static_cast<unsigned char>(text[end])) == 0 &&
               text[end] != '"' && text[end] != '\'' && text[end] != ',' && text[end] != ';' &&
               text[end] != '&') {
            ++end;
        }
        if (end > start && text.substr(start, end - start) != kSecretMark) {
            out.push_back(Replacement{start, end - start, std::string{kSecretMark}});
        }
        at = end;
    }
}

// ---- the paths table -------------------------------------------------------

/// Each place `needle` stands in `text` with `boundary` true of the bytes on
/// either side.
template <typename Boundary>
void occurrences(std::string_view text, std::string_view needle, std::string_view with,
                 const Boundary& boundary, std::vector<Replacement>& out) {
    if (needle.empty()) {
        return;
    }
    std::size_t from = 0;
    while (true) {
        const std::size_t at = text.find(needle, from);
        if (at == std::string_view::npos) {
            return;
        }
        const char before = at == 0 ? '\0' : text[at - 1];
        const char after = at + needle.size() < text.size() ? text[at + needle.size()] : '\0';
        if (boundary(before, after)) {
            out.push_back(Replacement{at, needle.size(), std::string{with}});
            from = at + needle.size();
        } else {
            from = at + 1;
        }
    }
}

bool path_end(char after) noexcept {
    return after == '\0' || after == '/' || after == '\\' || !word_byte(after);
}

/// How a folder can stand in text: as written, and -- for one spelled with
/// `\` -- with every `\` doubled, as JSON text holds it (a tool call's
/// arguments), and with `/`, as Windows also takes it. The longest first.
std::vector<std::string> spellings(const std::string& folder) {
    if (folder.find('\\') == std::string::npos) {
        return {folder};
    }
    std::string escaped;
    for (const char c : folder) {
        escaped += c;
        if (c == '\\') {
            escaped += '\\';
        }
    }
    std::string forward = folder;
    std::ranges::replace(forward, '\\', '/');
    return {escaped, folder, forward};
}

std::string rewrite_paths(std::string_view text, const ScrubPaths& paths, int& count) {
    std::string current{text};
    const auto pass = [&current, &count](auto&& collect) {
        std::vector<Replacement> found;
        collect(std::string_view{current}, found);
        if (!found.empty()) {
            current = apply(current, std::move(found), count);
        }
    };
    // The folder an ACP chat ran in, then the home: the longer, more
    // particular path first, so a folder inside the home reads `.`.
    // Each in every spelling the text can hold it in (`spellings`).
    if (paths.cwd.size() > 1) {
        for (const std::string& cwd : spellings(paths.cwd)) {
            pass([&cwd](std::string_view in, std::vector<Replacement>& out) {
                occurrences(in, cwd, ".", [](char, char after) { return path_end(after); }, out);
            });
        }
    }
    if (paths.home.size() > 1) {
        for (const std::string& home : spellings(paths.home)) {
            pass([&home](std::string_view in, std::vector<Replacement>& out) {
                occurrences(in, home, "~", [](char, char after) { return path_end(after); }, out);
            });
        }
    }
    if (paths.user.size() >= 2 && paths.user != "unknown") {
        pass([&paths](std::string_view in, std::vector<Replacement>& out) {
            occurrences(
                in, paths.user, kUserMark,
                [](char before, char after) {
                    const bool segment = (before == '/' || before == '\\') && path_end(after);
                    const bool login = !word_byte(before) && after == '@';
                    return segment || login;
                },
                out);
        });
    }
    if (paths.host.size() >= 3 && paths.host != "localhost") {
        const auto word = [](char before, char after) {
            return !word_byte(before) && before != '.' && !word_byte(after);
        };
        pass([&paths, &word](std::string_view in, std::vector<Replacement>& out) {
            occurrences(in, paths.host, kHostMark, word, out);
        });
        if (const std::size_t dot = paths.host.find('.'); dot != std::string::npos && dot >= 3) {
            const std::string label = paths.host.substr(0, dot);
            pass([&label, &word](std::string_view in, std::vector<Replacement>& out) {
                occurrences(in, label, kHostMark, word, out);
            });
        }
    }
    return current;
}

bool path_byte(char c) noexcept {
    return std::isspace(static_cast<unsigned char>(c)) == 0 && c != '"' && c != '\'' && c != '`' &&
           c != '<' && c != '>' && c != '(' && c != ')' && c != '[' && c != ']' && c != '{' &&
           c != '}' && c != ',' && c != ';' && c != '|';
}

bool path_start(char before) noexcept {
    return before == '\0' || std::isspace(static_cast<unsigned char>(before)) != 0 ||
           before == '"' || before == '\'' || before == '`' || before == '(' || before == '=' ||
           before == '[' || before == '{' || before == ',' || before == ':' || before == '>';
}

/// The absolute paths left in `text`: `/a/b` and `C:\a`, each once.
void unrewritten_paths(std::string_view text, std::vector<std::string>& out) {
    constexpr std::size_t kMostListed = 100;
    for (std::size_t at = 0; at < text.size() && out.size() < kMostListed; ++at) {
        const char before = at == 0 ? '\0' : text[at - 1];
        if (!path_start(before)) {
            continue;
        }
        const bool posix = text[at] == '/' && at + 1 < text.size() &&
                           (token_byte(text[at + 1]) || text[at + 1] == '.');
        const bool windows = at + 2 < text.size() &&
                             std::isalpha(static_cast<unsigned char>(text[at])) != 0 &&
                             text[at + 1] == ':' && text[at + 2] == '\\';
        if (!posix && !windows) {
            continue;
        }
        std::size_t end = at;
        while (end < text.size() && path_byte(text[end])) {
            ++end;
        }
        const std::string_view path = text.substr(at, end - at);
        const bool deep = windows || path.find('/', 1) != std::string_view::npos;
        if (deep && std::ranges::find(out, path) == out.end()) {
            out.emplace_back(path);
        }
        at = end;
    }
}

}  // namespace

void ScrubCounts::add(const ScrubCounts& other) {
    secret += other.secret;
    pattern += other.pattern;
    path += other.path;
    withheld += other.withheld;
    for (const std::string& path_left : other.unrewritten) {
        if (std::ranges::find(unrewritten, path_left) == unrewritten.end()) {
            unrewritten.push_back(path_left);
        }
    }
}

Scrubbed scrub(std::string_view text, const FindSecrets& finder, const ScrubPaths& paths) {
    Scrubbed result;
    std::string current{text};
    if (finder) {
        std::vector<Replacement> known;
        for (const auto& [at, length] : finder(current)) {
            known.push_back(Replacement{at, length, std::string{kSecretMark}});
        }
        if (!known.empty()) {
            current = apply(current, std::move(known), result.counts.secret);
        }
    }
    // Each shape over what the last left, so a mark is never matched again.
    for (const auto collect :
         {&private_key_blocks, &provider_keys, &bearer_headers, &secret_assignments}) {
        std::vector<Replacement> found;
        collect(current, found);
        if (!found.empty()) {
            current = apply(current, std::move(found), result.counts.pattern);
        }
    }
    current = rewrite_paths(current, paths, result.counts.path);
    unrewritten_paths(current, result.counts.unrewritten);
    result.text = std::move(current);
    return result;
}

bool credential_file(std::string_view path) {
    std::string lowered{path};
    std::ranges::transform(lowered, lowered.begin(), lower);
    std::ranges::replace(lowered, '\\', '/');
    const std::size_t slash = lowered.rfind('/');
    const std::string_view name = slash == std::string::npos
                                      ? std::string_view{lowered}
                                      : std::string_view{lowered}.substr(slash + 1);
    if (name == ".env" || name.starts_with(".env.") || name.ends_with(".pem") ||
        name.ends_with(".key") || name.starts_with("id_") || name.starts_with("credentials")) {
        return true;
    }
    const std::string framed = "/" + lowered;
    return framed.find("/secrets/") != std::string::npos;
}

std::string withheld_mark(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    return "[withheld: " + std::string{name} + "]";
}

}  // namespace apogee::training
