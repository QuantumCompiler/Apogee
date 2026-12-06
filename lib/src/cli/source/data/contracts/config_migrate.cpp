#include "contracts/config_migrate.h"

#include <nlohmann/json.hpp>

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "contracts/config.h"
#include "contracts/config_edit.h"
#include "contracts/config_yaml.h"
#include "contracts/jsonc.h"
#include "contracts/layout.h"

namespace apogee::harness {
namespace {

using Json = nlohmann::ordered_json;

// ---------------------------------------------------------------------------
// Where a YAML file's comments are.
// ---------------------------------------------------------------------------

enum class LineKind : std::uint8_t {
    Blank,
    Comment,       ///< a line that is only a comment
    Content,       ///< a line with YAML on it, perhaps a comment after
    Continuation,  ///< inside a block scalar: content, whatever it looks like
};

struct SourceLine {
    LineKind role = LineKind::Blank;
    std::size_t indent = 0;
    /// After the `#`: a Comment line's text, or a Content line's trailing one.
    std::string comment;
    bool trailing = false;
};

[[noreturn]] void refuse(std::size_t line, const std::string& what) {
    throw ConfigError("line " + std::to_string(line + 1) + ": " + what +
                      " -- migrate carries a file exactly or not at all; rewrite that by hand "
                      "and run it again");
}

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        const std::size_t next = end == std::string_view::npos ? text.size() : end + 1;
        end = end == std::string_view::npos ? text.size() : end;
        std::string_view line = text.substr(start, end - start);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.push_back(line);
        start = next;
    }
    return lines;
}

[[nodiscard]] bool is_gap(char c) {
    return c == ' ' || c == '\t';
}

/// A block scalar's header token: `|` or `>`, a chomping and an indentation
/// indicator in either order.
[[nodiscard]] bool block_header(std::string_view token) {
    if (token.empty() || (token.front() != '|' && token.front() != '>')) {
        return false;
    }
    token.remove_prefix(1);
    if (token.size() > 2) {
        return false;
    }
    return std::ranges::all_of(
        token, [](char c) { return c == '+' || c == '-' || (c >= '1' && c <= '9'); });
}

/// A block scalar opened on a line: its content sits indented past
/// `column`, and with `keep` (`|+`, `>+`) its trailing blank lines are its own
/// text -- else YAML chomps them, and they are the file's blank lines.
struct BlockOpen {
    std::size_t column = 0;
    bool keep = false;
    /// The header gives the text's indent (`|2`), measured from a parent this
    /// reader does not track: then every deeper line is text, as before.
    bool indicated = false;
    /// The text's indent, its first line with anything on it sets: a comment
    /// shallower than it ends the text, as YAML reads it.
    std::optional<std::size_t> text{};
};

/// Reads one line with YAML on it: where a trailing comment starts (outside
/// any quoted scalar), and whether a block scalar opens. Refuses what it
/// cannot read one line at a time.
std::optional<BlockOpen> scan_content(std::string_view line, std::size_t number, SourceLine& out) {
    std::size_t pos = out.indent;
    bool at_start = true;  // where a scalar may begin
    int depth = 0;         // inside flow brackets
    std::size_t token_begin = pos;
    std::optional<std::size_t> key_column;
    std::size_t dash_column = out.indent;
    std::size_t value_end = pos;
    for (; pos < line.size(); ++pos) {
        const char c = line[pos];
        if (is_gap(c)) {
            continue;
        }
        if (c == '#' && (pos == 0 || is_gap(line[pos - 1]))) {
            out.trailing = true;
            out.comment = std::string{line.substr(pos + 1)};
            break;
        }
        value_end = pos + 1;
        if (at_start && (c == '"' || c == '\'')) {
            token_begin = pos;
            std::size_t j = pos + 1;
            while (j < line.size()) {
                if (c == '"' && line[j] == '\\') {
                    j += 2;
                    continue;
                }
                if (line[j] == c) {
                    if (c == '\'' && j + 1 < line.size() && line[j + 1] == '\'') {
                        j += 2;
                        continue;
                    }
                    break;
                }
                ++j;
            }
            if (j >= line.size()) {
                refuse(number, "a quoted value continues onto the next line");
            }
            pos = j;
            value_end = pos + 1;
            at_start = false;
            continue;
        }
        if (at_start && (c == '&' || c == '!')) {
            // An anchor or a tag: the scalar after it may still be quoted.
            while (pos + 1 < line.size() && !is_gap(line[pos + 1])) {
                ++pos;
            }
            continue;
        }
        if (c == '[' || c == '{') {
            ++depth;
            at_start = true;
            continue;
        }
        if ((c == ']' || c == '}') && depth > 0) {
            --depth;
            at_start = false;
            continue;
        }
        if (c == ',' && depth > 0) {
            at_start = true;
            continue;
        }
        if (c == ':' && (pos + 1 == line.size() || is_gap(line[pos + 1]))) {
            if (depth == 0 && !key_column.has_value()) {
                key_column = token_begin;
            }
            at_start = true;
            continue;
        }
        if (c == '-' && at_start && depth == 0 &&
            (pos + 1 == line.size() || is_gap(line[pos + 1]))) {
            dash_column = pos;
            continue;
        }
        if (at_start) {
            token_begin = pos;
        }
        at_start = false;
    }
    if (depth > 0) {
        refuse(number, "a flow list or map continues onto the next line");
    }
    // A block scalar opens when the value is its header alone.
    std::size_t header = value_end;
    while (header > out.indent && !is_gap(line[header - 1])) {
        --header;
    }
    const std::string_view token = line.substr(header, value_end - header);
    if (block_header(token)) {
        return BlockOpen{.column = key_column.value_or(dash_column),
                         .keep = token.find('+') != std::string_view::npos,
                         .indicated = token.find_first_of("123456789") != std::string_view::npos,
                         .text = std::nullopt};
    }
    return std::nullopt;
}

/// The blank lines that end a block scalar's text, just before `end`: the
/// file's blank lines again, unless the scalar keeps them as its text.
void release_trailing_blanks(std::vector<SourceLine>& out,
                             const std::vector<std::string_view>& lines, std::size_t end,
                             const BlockOpen& block) {
    if (block.keep) {
        return;
    }
    for (std::size_t i = end; i-- > 0 && out[i].role == LineKind::Continuation &&
                              lines[i].find_first_not_of(" \t") == std::string_view::npos;) {
        out[i].role = LineKind::Blank;
    }
}

std::vector<SourceLine> classify(const std::vector<std::string_view>& lines) {
    std::vector<SourceLine> out(lines.size());
    std::optional<BlockOpen> block;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view line = lines[i];
        SourceLine& role = out[i];
        const std::size_t first = line.find_first_not_of(" \t");
        const bool blank = first == std::string_view::npos;
        role.indent = blank ? 0 : first;
        if (block.has_value()) {
            if (!blank && role.indent > block->column && !block->indicated &&
                !block->text.has_value()) {
                block->text = role.indent;
            }
            // Deeper than the key is the text -- but a comment shallower than
            // the text ends it.
            const bool ends = !blank && block->text.has_value() && role.indent < *block->text &&
                              line[first] == '#';
            if (blank || (role.indent > block->column && !ends)) {
                role.role = LineKind::Continuation;
                continue;
            }
            release_trailing_blanks(out, lines, i, *block);
            block.reset();
        }
        if (blank) {
            role.role = LineKind::Blank;
            continue;
        }
        if (line[first] == '#') {
            role.role = LineKind::Comment;
            role.comment = std::string{line.substr(first + 1)};
            continue;
        }
        role.role = LineKind::Content;
        block = scan_content(line, i, role);
    }
    if (block.has_value()) {
        release_trailing_blanks(out, lines, lines.size(), *block);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Writing it as JSONC.
// ---------------------------------------------------------------------------

[[nodiscard]] std::string json_text(const Json& value) {
    return value.dump(-1, ' ', false, Json::error_handler_t::replace);
}

[[nodiscard]] std::string scalar_text(const YAML::Node& node) {
    const Json value = json_of_yaml_scalar(node.Scalar(), node.Tag() == "?");
    if (value.is_number()) {
        return node.Scalar();  // the token as written: a JSON number by construction
    }
    return json_text(value);
}

[[nodiscard]] std::string inline_text(const YAML::Node& node) {
    std::string out;
    bool first = true;
    switch (node.Type()) {
        case YAML::NodeType::Map:
            out = "{";
            for (const auto& pair : node) {
                out += first ? "" : ", ";
                first = false;
                out += json_text(Json(pair.first.Scalar())) + ": " + inline_text(pair.second);
            }
            return out + "}";
        case YAML::NodeType::Sequence:
            out = "[";
            for (const auto& item : node) {
                out += first ? "" : ", ";
                first = false;
                out += inline_text(item);
            }
            return out + "]";
        case YAML::NodeType::Scalar:
            return scalar_text(node);
        case YAML::NodeType::Null:
        case YAML::NodeType::Undefined:
            break;
    }
    return "null";
}

[[nodiscard]] std::optional<std::size_t> line_of(const YAML::Node& node) {
    const YAML::Mark mark = node.Mark();
    if (mark.is_null() || mark.line < 0) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(mark.line);
}

/// Whether the writer puts `node` on one line, where it starts: a scalar, or
/// a collection written flow or empty.
[[nodiscard]] bool written_inline(const YAML::Node& node) {
    if (node.IsScalar()) {
        return true;
    }
    return (node.IsMap() || node.IsSequence()) &&
           (node.size() == 0 || node.Style() == YAML::EmitterStyle::Flow);
}

/// Marks the lines whose trailing comment the writer carries as it writes
/// them: each key's, each value's it writes on one line, each list item's.
/// Every other line with YAML on it -- a document marker, a directive, a tag
/// or anchor alone, a dash alone, a value carried onto a line of its own --
/// holds nothing written there, so `leading` carries its comment.
void mark_written(const YAML::Node& node, std::vector<bool>& written) {
    const auto mark = [&written](const YAML::Node& at) {
        if (const std::optional<std::size_t> line = line_of(at);
            line.has_value() && *line < written.size()) {
            written[*line] = true;
        }
    };
    if (node.IsMap()) {
        for (const auto& pair : node) {
            mark(pair.first);
            if (written_inline(pair.second)) {
                mark(pair.second);
            }
            mark_written(pair.second, written);
        }
    } else if (node.IsSequence()) {
        for (const auto& item : node) {
            mark(item);
            mark_written(item, written);
        }
    }
}

/// Refuses a key written twice in one mapping, block or flow: JSON holds a
/// key once, so one of the two values would be lost.
void refuse_twice_written(const YAML::Node& node) {
    if (node.IsMap()) {
        std::vector<std::pair<std::string, std::size_t>> seen;
        for (const auto& pair : node) {
            const std::size_t line = line_of(pair.first).value_or(0);
            if (pair.first.IsScalar()) {
                const std::string& key = pair.first.Scalar();
                const auto first =
                    std::ranges::find(seen, key, &std::pair<std::string, std::size_t>::first);
                if (first != seen.end()) {
                    refuse(line, "the key '" + key + "' is written again here, first on line " +
                                     std::to_string(first->second + 1) +
                                     ", and a JSON object holds a key once");
                }
                seen.emplace_back(key, line);
            }
            refuse_twice_written(pair.second);
        }
    } else if (node.IsSequence()) {
        for (const auto& item : node) {
            refuse_twice_written(item);
        }
    }
}

class Migrator {
public:
    /// `written` marks the lines the writer carries a trailing comment for
    /// itself (`mark_written`). With `sections`, a top-level key YAML leaves
    /// empty but for the commented examples indented under it -- the
    /// template's `backends:` -- becomes an empty object holding those
    /// comments, where a reader expects them, rather than `null` with its
    /// comments after it.
    Migrator(std::vector<SourceLine> roles, std::vector<bool> written, bool sections)
        : roles_(std::move(roles)),
          written_(std::move(written)),
          wrote_(roles_.size(), false),
          flushed_(roles_.size(), false),
          sections_(sections) {}

    /// The top-level keys written as objects that YAML read as null.
    [[nodiscard]] const std::vector<std::string>& emptied() const noexcept {
        return emptied_;
    }

    void document(const YAML::Node& root) {
        if (root.IsMap() && root.size() > 0) {
            // The file's header -- its leading comments up to the last blank
            // line before the first key -- stays above the brace.
            const std::optional<std::size_t> first = line_of(root.begin()->first);
            std::optional<std::size_t> header_end;
            for (std::size_t i = 0; first.has_value() && i < *first; ++i) {
                if (roles_[i].role == LineKind::Blank) {
                    header_end = i + 1;
                }
            }
            if (header_end.has_value()) {
                leading(*header_end, "");
            }
            open("{");
            members(root, "", std::nullopt);
            return;
        }
        if (!root.IsDefined() || root.IsNull()) {
            leading(roles_.size(), "");
            open("{}");
            return;
        }
        refuse(0, "the top level is not a mapping");
    }

    [[nodiscard]] std::string text(std::string_view newline) const {
        std::string out;
        for (const std::string& line : out_) {
            out += line;
            out += newline;
        }
        return out;
    }

    [[nodiscard]] std::size_t carried() const noexcept {
        return carried_;
    }

    /// The first line holding a comment the conversion did not carry.
    [[nodiscard]] std::optional<std::size_t> uncarried() const {
        for (std::size_t i = 0; i < roles_.size(); ++i) {
            if ((roles_[i].role == LineKind::Comment || roles_[i].trailing) && !flushed_[i]) {
                return i;
            }
        }
        return std::nullopt;
    }

private:
    void open(std::string line) {
        out_.push_back(std::move(line));
    }

    void append(std::string_view text) {
        out_.back() += text;
    }

    /// The blank and comment lines before `line`, each on a line of its own
    /// at `indent`. A line with YAML on it the writer wrote carried its own
    /// comment; on any other -- a marker, a directive, properties or a dash
    /// alone, a value carried on -- the comment goes on a line of its own here.
    void leading(std::size_t line, const std::string& indent) {
        for (; next_ < line && next_ < roles_.size(); ++next_) {
            const SourceLine& role = roles_[next_];
            if (role.role == LineKind::Blank) {
                open("");
            } else if (role.role == LineKind::Comment ||
                       (role.role == LineKind::Content && role.trailing && !written_[next_] &&
                        !flushed_[next_])) {
                open(indent + "//" + role.comment);
                carry(next_);
            }
        }
    }

    void carry(std::size_t line) {
        flushed_[line] = true;
        ++carried_;
    }

    /// Whether the first line after `line` with anything on it is a comment
    /// indented past `column`.
    [[nodiscard]] bool commented_under(std::size_t line, std::size_t column) const {
        for (std::size_t i = line + 1; i < roles_.size(); ++i) {
            if (roles_[i].role == LineKind::Blank) {
                continue;
            }
            return roles_[i].role == LineKind::Comment && roles_[i].indent > column;
        }
        return false;
    }

    void past(std::size_t line) {
        next_ = std::max(next_, line + 1);
    }

    /// A container's closing comments: those at or past its members' column
    /// before anything shallower -- the YAML spelling of "still inside" --
    /// over the rest of what was written above (a block scalar's text, a
    /// plain scalar carried on, a value on the line after its key) and lines
    /// that write nothing (a marker, a dash alone), never past a line the
    /// writer has still to write.
    void tail(std::size_t column, const std::string& indent) {
        std::size_t take = next_;
        for (std::size_t i = next_; i < roles_.size(); ++i) {
            const SourceLine& role = roles_[i];
            if (role.role == LineKind::Blank || role.role == LineKind::Continuation) {
                continue;
            }
            if (role.role == LineKind::Comment && role.indent >= column) {
                take = i + 1;
                continue;
            }
            if (role.role == LineKind::Content && !written_[i] && role.indent >= column) {
                take = role.trailing ? i + 1 : take;
                continue;
            }
            if (role.role == LineKind::Content && wrote_[i]) {
                continue;  // a value written above, on a line after its key's
            }
            break;
        }
        leading(take, indent);
    }

    /// `line`'s trailing comment, after what was just written there.
    void trailing(std::optional<std::size_t> line) {
        if (!line.has_value() || *line >= roles_.size()) {
            return;
        }
        wrote_[*line] = true;
        if (flushed_[*line] || !roles_[*line].trailing) {
            return;
        }
        append(" //" + roles_[*line].comment);
        carry(*line);
    }

    void value(const YAML::Node& node, const std::string& indent,
               std::optional<std::size_t> owner) {
        switch (node.Type()) {
            case YAML::NodeType::Map:
                if (written_inline(node)) {
                    append(inline_text(node));
                    return;
                }
                append("{");
                members(node, indent, owner);
                return;
            case YAML::NodeType::Sequence:
                if (written_inline(node)) {
                    append(inline_text(node));
                    return;
                }
                append("[");
                items(node, indent, owner);
                return;
            case YAML::NodeType::Scalar:
                append(scalar_text(node));
                return;
            case YAML::NodeType::Null:
            case YAML::NodeType::Undefined:
                break;
        }
        append("null");
    }

    void members(const YAML::Node& node, const std::string& indent,
                 std::optional<std::size_t> owner) {
        const std::string inner = indent + "  ";
        const std::optional<std::size_t> first = line_of(node.begin()->first);
        if (owner.has_value() && first.has_value() && *first > *owner) {
            trailing(owner);
        }
        const std::size_t column =
            first.has_value() ? static_cast<std::size_t>(node.begin()->first.Mark().column) : 0;
        std::size_t remaining = node.size();
        for (const auto& pair : node) {
            const std::optional<std::size_t> line = line_of(pair.first);
            if (!pair.first.IsScalar()) {
                refuse(line.value_or(0), "a key that is not a plain name");
            }
            if (line.has_value()) {
                leading(*line, inner);
                past(*line);
            }
            open(inner + json_text(Json(pair.first.Scalar())) + ": ");
            if (sections_ && !owner.has_value() && line.has_value() && pair.second.IsNull() &&
                commented_under(*line, column)) {
                append("{");
                past(*line);
                tail(column + 1, inner + "  ");
                open(inner + "}");
                emptied_.push_back(pair.first.Scalar());
            } else {
                value(pair.second, inner, line);
            }
            if (--remaining > 0) {
                append(",");
            }
            // After the comma, never before it: `"key": 1, // note`.
            trailing(line);
            if (written_inline(pair.second)) {
                // A value on a line of its own -- `allowed_hosts:` over
                // `  [docs.python.org] # c` -- brings its comment with it.
                trailing(line_of(pair.second));
            }
        }
        tail(column, inner);
        open(indent + "}");
    }

    void items(const YAML::Node& node, const std::string& indent,
               std::optional<std::size_t> owner) {
        const std::string inner = indent + "  ";
        const std::optional<std::size_t> first = line_of(node[0]);
        if (owner.has_value() && first.has_value() && *first > *owner) {
            trailing(owner);
        }
        const std::size_t column =
            first.has_value() && *first < roles_.size() ? roles_[*first].indent : 0;
        std::size_t remaining = node.size();
        for (const auto& item : node) {
            const std::optional<std::size_t> line = line_of(item);
            if (line.has_value()) {
                leading(*line, inner);
                past(*line);
            }
            open(inner);
            value(item, inner, line);
            if (--remaining > 0) {
                append(",");
            }
            trailing(line);
        }
        tail(column, inner);
        open(indent + "]");
    }

    std::vector<SourceLine> roles_;
    std::vector<bool> written_;
    /// The lines of `written_` written so far.
    std::vector<bool> wrote_;
    /// The lines whose comment is carried.
    std::vector<bool> flushed_;
    std::vector<std::string> out_;
    std::size_t next_ = 0;
    std::size_t carried_ = 0;
    bool sections_ = false;
    std::vector<std::string> emptied_;
};

// ---------------------------------------------------------------------------
// Upgrade.
// ---------------------------------------------------------------------------

/// One option the template has and the config lacks, located in both.
struct Gap {
    std::string path;                       ///< dotted
    const jsonc::Value* live = nullptr;     ///< the object it goes into
    const jsonc::Value* written = nullptr;  ///< the template's object holding it
    std::size_t index = 0;                  ///< its place in `written`
};

void find_gaps(std::string_view tmpl, const jsonc::Value& written, const jsonc::Value& live,
               const std::string& prefix, std::vector<Gap>& out, bool first_only) {
    for (std::size_t i = 0; i < written.keys.size(); ++i) {
        if (first_only && !out.empty()) {
            return;
        }
        const std::string path = prefix.empty() ? written.keys[i] : prefix + "." + written.keys[i];
        const auto found = std::ranges::find(live.keys, written.keys[i]);
        if (found == live.keys.end()) {
            out.push_back(Gap{path, &live, &written, i});
            continue;
        }
        const jsonc::Value& inner =
            live.children[static_cast<std::size_t>(found - live.keys.begin())];
        if (written.children[i].kind == jsonc::Kind::Object && inner.kind == jsonc::Kind::Object) {
            find_gaps(tmpl, written.children[i], inner, path, out, first_only);
        }
    }
}

[[nodiscard]] std::size_t start_of_line(std::string_view text, std::size_t pos) {
    const std::size_t newline = pos == 0 ? std::string_view::npos : text.rfind('\n', pos - 1);
    return newline == std::string_view::npos ? 0 : newline + 1;
}

[[nodiscard]] std::string_view trimmed(std::string_view line) {
    const std::size_t first = line.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t last = line.find_last_not_of(" \t\r");
    return line.substr(first, last - first + 1);
}

/// Where the inserted option's lines start, in the config: its siblings'
/// indentation, or one step in from an empty object's braces.
[[nodiscard]] std::string member_indent(std::string_view text, const jsonc::Value& object,
                                        std::optional<std::size_t> after) {
    if (!object.children.empty()) {
        return jsonc::indent_at(text, object.key_begins[after.value_or(0)]);
    }
    const std::size_t close = object.end - 1;
    if (trimmed(text.substr(start_of_line(text, close), close - start_of_line(text, close)))
            .empty()) {
        return jsonc::indent_at(text, close) + "  ";
    }
    return jsonc::indent_at(text, object.begin) + "  ";
}

// ---------------------------------------------------------------------------
// Commented options (55g): what the template teaches in a comment alone.
// ---------------------------------------------------------------------------

/// How many of `lines`, from `from` up to `to`, read `text` once trimmed.
[[nodiscard]] std::size_t count_lines(const std::vector<std::string_view>& lines,
                                      std::string_view text, std::size_t from, std::size_t to) {
    std::size_t count = 0;
    for (std::size_t i = from; i < to && i < lines.size(); ++i) {
        if (trimmed(lines[i]) == text) {
            ++count;
        }
    }
    return count;
}

/// The one line of `lines`, from `from` up to `to`, that reads `text` once
/// trimmed; nullopt when none does, or more than one.
[[nodiscard]] std::optional<std::size_t> only_line(const std::vector<std::string_view>& lines,
                                                   std::string_view text, std::size_t from,
                                                   std::size_t to) {
    std::optional<std::size_t> found;
    for (std::size_t i = from; i < to && i < lines.size(); ++i) {
        if (trimmed(lines[i]) == text) {
            if (found.has_value()) {
                return std::nullopt;
            }
            found = i;
        }
    }
    return found;
}

/// The line of `text` byte `pos` is on, counting from 0.
[[nodiscard]] std::size_t line_at(std::string_view text, std::size_t pos) {
    return static_cast<std::size_t>(
        std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(pos), '\n'));
}

/// The leading whitespace of `line`.
[[nodiscard]] std::string_view indent_of(std::string_view line) {
    return line.substr(0, line.find_first_not_of(" \t"));
}

/// A commented option's block in the template, by line: the line `opens`
/// reads -- a bare `//` line just above it with it -- through the first
/// after it that `closes` reads, and how many blank lines stand above it.
struct Block {
    std::size_t first = 0;
    std::size_t last = 0;
    std::size_t lead = 0;
};

[[nodiscard]] std::optional<Block> find_block(const std::vector<std::string_view>& lines,
                                              const CommentedOption& option) {
    const std::optional<std::size_t> opens = only_line(lines, option.opens, 0, lines.size());
    if (!opens.has_value()) {
        return std::nullopt;
    }
    Block block{*opens, *opens, 0};
    while (block.last < lines.size() && trimmed(lines[block.last]) != option.closes) {
        ++block.last;
    }
    if (block.last == lines.size()) {
        return std::nullopt;
    }
    while (block.first > 0 && trimmed(lines[block.first - 1]) == "//") {
        --block.first;
    }
    while (block.first > block.lead && trimmed(lines[block.first - block.lead - 1]).empty()) {
        ++block.lead;
    }
    return block;
}

/// The keys down to the innermost object of `root` whose braces hold byte
/// `pos` -- empty for the top level.
[[nodiscard]] std::vector<std::string> object_path_at(const jsonc::Value& root, std::size_t pos) {
    std::vector<std::string> path;
    const jsonc::Value* object = &root;
    for (bool deeper = true; deeper;) {
        deeper = false;
        for (std::size_t i = 0; i < object->children.size(); ++i) {
            const jsonc::Value& child = object->children[i];
            if (child.kind == jsonc::Kind::Object && child.begin < pos && pos < child.end) {
                path.push_back(object->keys[i]);
                object = &child;
                deeper = true;
                break;
            }
        }
    }
    return path;
}

/// The object `path` names in `root`, or nullptr when the file has none there.
[[nodiscard]] const jsonc::Value* object_at(const jsonc::Value& root,
                                            const std::vector<std::string>& path) {
    const jsonc::Value* object = &root;
    for (const std::string& key : path) {
        if (object->kind != jsonc::Kind::Object) {
            return nullptr;
        }
        const auto found = std::ranges::find(object->keys, key);
        if (found == object->keys.end()) {
            return nullptr;
        }
        object = &object->children[static_cast<std::size_t>(found - object->keys.begin())];
    }
    return object->kind == jsonc::Kind::Object ? object : nullptr;
}

/// Where a commented option goes in a config, and its lines as they go in.
struct Placement {
    std::size_t before = 0;  ///< the line it goes in front of
    std::vector<std::string> lines{};
};

/// Where `option`'s block goes in `text`, a config lacking it: in the object
/// the template holds it in, beside the line the template has right after it
/// -- else right before it -- when the file has that line once and the
/// template once, so it lands where the template puts it; else last in that
/// object. nullopt when this template carries no such block, the file holds
/// it already (its first line, anywhere, or since 57f the key it teaches, in
/// that object), or the file has no such object, or writes it on one line (a
/// block cannot go inside it without rewriting a line of the file's). One
/// rule, so upgrade and `check`'s count cannot disagree.
[[nodiscard]] std::optional<Placement> place(std::string_view text, std::string_view tmpl,
                                             const jsonc::Value& written,
                                             const CommentedOption& option) {
    const std::vector<std::string_view> from = split_lines(tmpl);
    const std::optional<Block> block = find_block(from, option);
    if (!block.has_value()) {
        return std::nullopt;
    }
    const std::vector<std::string_view> lines = split_lines(text);
    if (count_lines(lines, option.opens, 0, lines.size()) > 0) {
        return std::nullopt;
    }
    const std::optional<jsonc::Value> live = jsonc::parse_document(text);
    if (!live.has_value()) {
        return std::nullopt;
    }
    const std::size_t at = static_cast<std::size_t>(from[block->first].data() - tmpl.data());
    const jsonc::Value* object = object_at(*live, object_path_at(written, at));
    if (object == nullptr) {
        return std::nullopt;
    }
    // A file that writes the key itself has the option, whatever its
    // comments say: its example would go in beside the live key (57f).
    if (!option.key.empty() && std::ranges::find(object->keys, option.key) != object->keys.end()) {
        return std::nullopt;
    }
    const std::size_t open = line_at(text, object->begin);
    const std::size_t close = line_at(text, object->end - 1);
    if (open == close || !trimmed(lines[close]).starts_with('}')) {
        return std::nullopt;
    }

    // The template's lines, each moved from one indentation to another.
    const auto carried = [&](std::string_view was, std::string_view now, bool lead) {
        std::vector<std::string> out;
        for (std::size_t i = block->first - (lead ? block->lead : 0); i <= block->last; ++i) {
            const std::string_view line = from[i];
            if (trimmed(line).empty()) {
                out.emplace_back();
            } else if (line.starts_with(was)) {
                out.push_back(std::string{now} + std::string{line.substr(was.size())});
            } else {
                out.emplace_back(line);
            }
        }
        return out;
    };
    // The line after it in the template, found once in both.
    std::size_t next = block->last + 1;
    while (next < from.size() && trimmed(from[next]).empty()) {
        ++next;
    }
    if (next < from.size() && count_lines(from, trimmed(from[next]), 0, from.size()) == 1) {
        if (const std::optional<std::size_t> anchor =
                only_line(lines, trimmed(from[next]), open + 1, close);
            anchor.has_value()) {
            // Right after what precedes that line, so the file's own blank
            // lines stay between the block and it.
            std::size_t before = *anchor;
            while (before > open + 1 && trimmed(lines[before - 1]).empty()) {
                --before;
            }
            return Placement{before, carried(indent_of(from[next]), indent_of(lines[*anchor]),
                                             /*lead=*/true)};
        }
    }
    // Else the line before it, found once in both.
    if (block->first > block->lead) {
        const std::string_view above = trimmed(from[block->first - block->lead - 1]);
        if (count_lines(from, above, 0, from.size()) == 1) {
            if (const std::optional<std::size_t> anchor = only_line(lines, above, open + 1, close);
                anchor.has_value()) {
                return Placement{*anchor + 1,
                                 carried(indent_of(from[block->first - block->lead - 1]),
                                         indent_of(lines[*anchor]), /*lead=*/true)};
            }
        }
    }
    // Else last in its object, a paragraph of its own: a blank line above it
    // unless it opens the object, and no bare `//` joining it to the text
    // that stood above it in the template.
    std::vector<std::string> out;
    if (close > open + 1 && !trimmed(lines[close - 1]).empty()) {
        out.emplace_back();
    }
    bool opening = true;
    for (std::string& line : carried(indent_of(from[block->first]),
                                     member_indent(text, *object, std::nullopt), false)) {
        opening = opening && trimmed(line) == "//";
        if (!opening) {
            out.push_back(std::move(line));
        }
    }
    return Placement{close, std::move(out)};
}

/// `text` with `placement`'s lines in front of its line, in its newlines.
[[nodiscard]] std::string placed(std::string_view text, const Placement& placement) {
    const std::vector<std::string_view> lines = split_lines(text);
    const std::size_t at = static_cast<std::size_t>(lines[placement.before].data() - text.data());
    const std::string newline = jsonc::newline_of(text);
    std::string inserted;
    for (const std::string& line : placement.lines) {
        inserted += line + newline;
    }
    return std::string{text.substr(0, at)} + inserted + std::string{text.substr(at)};
}

/// The commented options `template_text` carries, in the order it does.
[[nodiscard]] std::vector<CommentedOption> carried_options(std::string_view template_text) {
    const std::vector<std::string_view> lines = split_lines(template_text);
    std::vector<std::pair<std::size_t, CommentedOption>> found;
    for (const CommentedOption& option : commented_options()) {
        if (const std::optional<Block> block = find_block(lines, option); block.has_value()) {
            found.emplace_back(block->first, option);
        }
    }
    std::ranges::stable_sort(found, {}, &std::pair<std::size_t, CommentedOption>::first);
    std::vector<CommentedOption> out;
    for (const auto& entry : found) {
        out.push_back(entry.second);
    }
    return out;
}

}  // namespace

namespace {

/// The byte-order mark a UTF-8 text may open with.
constexpr std::string_view kUtf8Mark = "\xEF\xBB\xBF";

/// Refuses a text that is not UTF-8, naming what it is (`foreign_encoding`,
/// the editor's own reading): yaml-cpp would decode it while every line here
/// is read as bytes, so its comments were lost with exit 0.
void refuse_encoding(std::string_view text) {
    const std::optional<ForeignEncoding> foreign = foreign_encoding(text);
    if (!foreign.has_value()) {
        return;
    }
    if (!foreign->encoding.empty()) {
        throw ConfigError("this config is " + std::string{foreign->encoding} +
                          ", not UTF-8 -- save it as UTF-8 and run it again");
    }
    throw ConfigError("this config holds a NUL byte at offset " + std::to_string(foreign->nul) +
                      ", which no UTF-8 text does -- save it as UTF-8 and run it again");
}

/// Refuses a conversion whose values differ from the file's, naming the
/// first top-level key whose value does.
[[noreturn]] void refuse_values(const YAML::Node& root, const Json& expected, const Json& got) {
    if (root.IsMap() && got.is_object()) {
        for (const auto& pair : root) {
            const std::string& key = pair.first.Scalar();
            if (!got.contains(key) || !expected.contains(key) || got.at(key) != expected.at(key)) {
                refuse(line_of(pair.first).value_or(0),
                       "the value of '" + key + "' does not convert exactly");
            }
        }
    }
    refuse(0, "the file's values do not convert exactly");
}

Migration convert(std::string_view yaml, bool sections) {
    // One text: UTF-8, read past its byte-order mark as every reader of the
    // config reads it.
    refuse_encoding(yaml);
    if (yaml.starts_with(kUtf8Mark)) {
        yaml.remove_prefix(kUtf8Mark.size());
    }
    // One document: the loader reads the first alone, so a later one holding
    // content would be left out of the JSON.
    if (const std::optional<LaterDocument> later = later_yaml_document(yaml); later.has_value()) {
        refuse(later->line,
               "a second YAML document starts here, and Apogee reads only the first document");
    }
    YAML::Node root;
    try {
        root = YAML::Load(std::string{yaml});
    } catch (const YAML::Exception& e) {
        throw ConfigError(std::string{"not valid YAML: "} + e.what());
    }
    refuse_twice_written(root);
    const std::vector<std::string_view> lines = split_lines(yaml);
    std::vector<bool> written(lines.size(), false);
    mark_written(root, written);

    Migrator migrator{classify(lines), std::move(written), sections};
    migrator.document(root);
    Migration out{migrator.text(jsonc::newline_of(yaml)), migrator.carried()};

    // Lossless or nothing: every comment carried, once, and the same values
    // -- each refusal naming its line.
    if (const std::optional<std::size_t> line = migrator.uncarried(); line.has_value()) {
        refuse(*line, "a comment the conversion finds no place for");
    }
    Json expected = json_of_yaml(yaml, Json{});
    if (expected.is_null()) {
        expected = Json::object();
    }
    for (const std::string& key : migrator.emptied()) {
        expected[key] = Json::object();
    }
    if (const Json got = jsonc::parse_json(out.text); got != expected) {
        refuse_values(root, expected, got);
    }
    return out;
}

}  // namespace

Migration migrate_config_text(std::string_view yaml) {
    // An empty section is an empty object to every reader of the config; a
    // file whose reader says otherwise keeps its nulls.
    Migration sectioned = convert(yaml, true);
    try {
        (void)parse_config(sectioned.text, "<migrated config>");
        return sectioned;
    } catch (const ConfigError&) {
        return convert(yaml, false);
    }
}

MigrationReport migrate_config_file(const std::filesystem::path& path) {
    std::error_code code;
    if (!std::filesystem::is_regular_file(path, code)) {
        throw ConfigEditError(path.string() + ": no config file there to migrate");
    }
    const std::string original = read_config_file(path);
    // Named before the loader reads it, which would decode it.
    refuse_encoding(original);
    if (jsonc::looks_like_jsonc(original)) {
        throw ConfigEditError(path.string() + " is already JSON -- there is nothing to migrate");
    }
    std::filesystem::path target = path;
    target.replace_extension(".json");
    std::filesystem::path backup = path;
    backup += ".bak";
    if (target != path && std::filesystem::exists(target, code)) {
        throw ConfigEditError("both " + path.string() + " and " + target.string() +
                              " exist, and which one is current is yours to say -- move one "
                              "aside, then run it again");
    }
    if (std::filesystem::exists(backup, code)) {
        throw ConfigEditError(backup.string() +
                              " already exists -- move it aside so the original can be kept "
                              "there, then run it again");
    }
    (void)parse_config(original, path.string());
    const Migration migration = migrate_config_text(original);
    (void)parse_config(migration.text, "<migrated config>");

    // The JSONC first: an interruption before the move leaves the original
    // where it was, and the move itself is one rename.
    if (target == path) {
        // Both owner-only (63g): either may carry an inline key.
        write_file_atomically(backup, original, /*private_mode=*/true);
        write_file_atomically(path, migration.text, /*private_mode=*/true);
    } else {
        write_file_atomically(target, migration.text, /*private_mode=*/true);
        std::filesystem::rename(path, backup, code);
        if (code) {
            std::error_code cleanup;
            std::filesystem::remove(target, cleanup);
            throw ConfigEditError(path.string() + ": cannot move it to " + backup.string() + ": " +
                                  code.message());
        }
        // The original, kept, is as private as the config it was (63g).
        if (supports_private_modes()) {
            std::filesystem::permissions(
                backup, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                std::filesystem::perm_options::replace, code);
        }
    }
    MigrationReport report{path, target, backup, migration.comments, 0};
    const Json migrated = jsonc::parse_json(migration.text);
    report.keys = migrated.is_object() ? migrated.size() : 0;
    return report;
}

std::vector<CommentedOption> commented_options() {
    // Since 0.1.5, the first release whose starter config was JSONC: each a
    // block the release added, an option it teaches in a comment alone. A
    // block that rewrites lines an older file already has -- 0.1.6's
    // thinking_display, a line added inside the `ui` example -- is not one
    // upgrade can carry, since it never rewrites a line of the file's.
    return {
        {.release = "0.1.9",
         .option = "models.default_video",
         .opens = "// The pipeline `apogee video generate` runs when --model names none: a",
         .closes = R"(// "default_video": "Wan-AI--Wan2.2-TI2V-5B-Diffusers")",
         .key = "default_video"},
        {.release = "0.1.9",
         .option = "review",
         .opens = "// Review sweep targets: what `apogee review sweep` watches -- a repository, or",
         .closes = "// },",
         .key = "review"},
        {.release = "0.1.9",
         .option = "backends.*.server_tools",
         .opens = "// A vendor's own server-side tools -- its web search, its code execution --",
         .closes = "// `apogee config set-backend <name> --server-tools web_search` writes it."},
        {.release = "0.2.0",
         .option = "backends.*.system_prompt",
         .opens = "// Any entry below may also carry a system_prompt: the system prompt",
         .closes = R"(//   "system_prompt": "Answer in one short paragraph.")"},
        {.release = "0.2.0",
         .option = "backends.*.host (ollama-cli)",
         .opens = "// ── Ollama through its CLI ──────────────────────────────────────────────────",
         .closes = "// },"},
        {.release = "0.2.0",
         .option = "backends.*.adapters (llamacpp)",
         .opens = "// adapters applies LoRA adapters over the model as it loads -- GGUF LoRA",
         .closes = R"(//   "adapters": [{"path": "/adapters/style.gguf", "scale": 0.8, )"
                   R"("base_sha256": "..."}])"},
        {.release = "0.2.0",
         .option = "backends.*.adapters (mlx)",
         .opens = "// adapters applies one adapter directory over the model as it loads --",
         .closes = "//   apogee config set-backend mlx --adapters <adapter directory>"},
        {.release = "0.2.0",
         .option = "backends.*.draft, draft_block_size (mlx)",
         .opens = "// draft runs a drafter beside the model -- an MLX directory mlx-vlm builds",
         .closes = R"(//   "draft_block_size": 4)"},
        {.release = "0.2.1",
         .option = "backends.*.mcp_serve",
         .opens = "// mcp_serve lists the model calls `apogee mcp serve` may make on an entry",
         .closes = R"(//   "mcp_serve": ["complete"])"},
        {.release = "0.2.4",
         .option = "backends.*.price",
         .opens = "// Any API entry above may also carry a price: what you pay its vendor per",
         .closes = R"(//   "price": {"input_per_million": 3, "output_per_million": 15})"},
        {.release = "0.2.4",
         .option = "usage",
         .opens = "// `apogee serve` counts what each person it serves used, one private file a",
         .closes = "// },",
         .key = "usage"},
        {.release = "0.2.4",
         .option = "serve",
         .opens = "// How clients connect to `apogee serve`, the one command that listens on a",
         .closes = "// },",
         .key = "serve"},
    };
}

std::vector<std::string> missing_template_options(std::string_view content,
                                                  std::string_view template_text) {
    std::vector<std::string> out;
    if (!jsonc::looks_like_jsonc(content)) {
        return out;
    }
    try {
        const std::optional<jsonc::Value> live = jsonc::parse_document(content);
        const jsonc::Value written = jsonc::parse(template_text);
        if (!live.has_value() || live->kind != jsonc::Kind::Object) {
            return out;
        }
        std::vector<Gap> gaps;
        find_gaps(template_text, written, *live, "", gaps, false);
        for (const Gap& gap : gaps) {
            out.push_back(gap.path);
        }
        // And what it teaches in a comment alone (55g), where upgrade can
        // put it.
        for (const CommentedOption& option : carried_options(template_text)) {
            if (place(content, template_text, written, option).has_value()) {
                out.emplace_back(option.option);
            }
        }
    } catch (const jsonc::JsoncError&) {
        // A config that does not parse is check's Config failure, not a gap.
    }
    return out;
}

std::vector<std::string> missing_template_options(std::string_view content) {
    return missing_template_options(content, config_template());
}

namespace {

/// `upgrade` once every key is in (55g): each commented option the template
/// carries and the file lacks, its block put where `place` says, in the
/// template's order -- so one block placed is the next one's neighbour. Only
/// comments go in: the file's values are held to what they were.
void add_commented_options(Upgrade& out, std::string_view template_text,
                           const jsonc::Value& written) {
    const Json values = jsonc::parse_json(out.text);
    for (const CommentedOption& option : carried_options(template_text)) {
        if (const std::optional<Placement> placement =
                place(out.text, template_text, written, option);
            placement.has_value()) {
            out.text = placed(out.text, *placement);
            out.added.emplace_back(option.option);
        }
    }
    if (jsonc::parse_json(out.text) != values) {
        throw ConfigEditError(
            "the upgrade did not carry the file's values exactly -- the file "
            "was left as it was");
    }
}

Upgrade upgrade(std::string_view content, std::string_view template_text) {
    Upgrade out{std::string{content}, {}};
    const jsonc::Value written = jsonc::parse(template_text);
    // Each round inserts one option the file lacked; more rounds than the
    // template has options would be an insertion that did not land.
    const auto options = static_cast<std::size_t>(std::ranges::count(template_text, ':'));
    for (std::size_t round = 0; round <= options; ++round) {
        const jsonc::Value live = jsonc::parse(out.text);
        std::vector<Gap> gaps;
        find_gaps(template_text, written, live, "", gaps, true);
        if (gaps.empty()) {
            add_commented_options(out, template_text, written);
            return out;
        }
        const Gap& gap = gaps.front();
        const jsonc::Value& object = *gap.live;
        const jsonc::Value& from = *gap.written;
        const std::string& key = from.keys[gap.index];

        // After the option the template puts before it that the file has.
        std::optional<std::size_t> after;
        for (std::size_t j = gap.index; j-- > 0 && !after.has_value();) {
            const auto found = std::ranges::find(object.keys, from.keys[j]);
            if (found != object.keys.end()) {
                after = static_cast<std::size_t>(found - object.keys.begin());
            }
        }

        // The option's lines in the template: the comments directly above
        // it, the member, and a comment after its value on its last line.
        const std::size_t key_begin = from.key_begins[gap.index];
        const jsonc::Value& value = from.children[gap.index];
        const std::size_t first_line = start_of_line(template_text, key_begin);
        const std::string template_indent = jsonc::indent_at(template_text, key_begin);
        std::vector<std::string> lines;
        std::size_t cursor = first_line;
        while (cursor > 0) {
            const std::size_t above = start_of_line(template_text, cursor - 1);
            const std::string_view line = template_text.substr(above, cursor - 1 - above);
            if (!trimmed(line).starts_with("//")) {
                if (trimmed(line).empty() && after.has_value()) {
                    lines.insert(lines.begin(), "");
                }
                break;
            }
            lines.insert(
                lines.begin(),
                std::string{line.ends_with('\r') ? line.substr(0, line.size() - 1) : line});
            cursor = above;
        }
        std::size_t member_line = first_line;
        while (member_line < value.end) {
            const std::size_t end =
                std::min<std::size_t>(template_text.find('\n', member_line), value.end);
            std::string_view line = template_text.substr(member_line, end - member_line);
            if (line.ends_with('\r')) {
                line.remove_suffix(1);
            }
            lines.emplace_back(line);
            member_line = end + 1;
        }
        std::size_t pos = value.end;
        while (pos < template_text.size() &&
               (template_text[pos] == ' ' || template_text[pos] == '\t')) {
            ++pos;
        }
        if (pos < template_text.size() && template_text[pos] == ',') {
            ++pos;
        }
        std::string comment;
        std::size_t gap_end = pos;
        while (gap_end < template_text.size() &&
               (template_text[gap_end] == ' ' || template_text[gap_end] == '\t')) {
            ++gap_end;
        }
        if (template_text.substr(gap_end, 2) == "//") {
            std::size_t end = template_text.find('\n', gap_end);
            end = end == std::string_view::npos ? template_text.size() : end;
            if (end > gap_end && template_text[end - 1] == '\r') {
                --end;
            }
            comment = std::string{template_text.substr(pos, end - pos)};
        }

        // Re-indented to the file's own.
        const std::string indent = member_indent(out.text, object, after);
        for (std::string& line : lines) {
            if (line.starts_with(template_indent)) {
                line = indent + line.substr(template_indent.size());
            }
        }
        const std::size_t comma_at = lines.back().size();
        lines.back() += comment;
        out.text = jsonc::insert_lines(out.text, object, after, key, std::move(lines), comma_at,
                                       jsonc::to_json(value, template_text));
        out.added.push_back(gap.path);
    }
    throw ConfigEditError("the upgrade did not settle -- the file was left as it was");
}

}  // namespace

Upgrade upgrade_config_text(std::string_view content, std::string_view template_text) {
    if (!jsonc::looks_like_jsonc(content)) {
        return Upgrade{std::string{content}, {}};
    }
    try {
        return upgrade(content, template_text);
    } catch (const jsonc::JsoncError& e) {
        throw ConfigEditError(std::string{"the upgrade could not be applied -- the file was left "
                                          "as it was: "} +
                              e.what());
    }
}

}  // namespace apogee::harness
