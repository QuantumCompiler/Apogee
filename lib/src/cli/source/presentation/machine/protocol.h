#pragma once

#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

/// Machine mode's vocabulary, declared once as data (28g).
///
/// Every line type the protocol has -- each event the child writes, each line
/// a driver may send -- with its fields: the JSON type, whether it is always
/// there, what it means. Three views read this one declaration, so none can
/// drift from another:
///
///   - `capabilities` on the `session` event announces the outbound types
///     and the inbound ones a session reads (28d);
///   - `apogee __machine-schema` prints it as a JSON Schema (draft 2020-12)
///     a host validates a stream against or generates its types from -- the
///     binary prints the schema of exactly the build that runs it, and the
///     release archives carry the same bytes as `machine-schema.json`;
///   - `cli.machine_schema_conformance` holds it to what `json_reporter.cpp`
///     emits and parses and to what `machine-mode.md` documents, and the
///     unit suite holds every emitter's keys to it.
///
/// The schema states the stability promise structurally: an unknown `type`
/// validates (only a known type is held to its definition), every event
/// admits fields it does not name, and a value a field may grow (a
/// `finish_reason`, a `kind`) is a string, never a closed enum.
namespace apogee::commands {

/// Bumped only when an existing event's meaning changes.
///
/// Adding a new event type does **not** bump it: drivers are required to
/// ignore unknown types, so an addition is compatible by construction. The
/// version exists for the case that is not — a field changing meaning under a
/// name a driver already reads.
inline constexpr int kMachineProtocolVersion = 1;

/// The vocabulary's version (28d, 28g): a date, moved when the vocabulary a
/// release ships grows -- a new event type, a new field, a new inbound type.
/// `capabilities.schema` and the schema artifact carry it, so a host can
/// tell two builds' streams apart without diffing them. Unlike
/// `protocol_version` it says nothing about compatibility: every growth is
/// additive under the stability promise.
inline constexpr std::string_view kMachineSchemaVersion = "2026-12-05";

struct FieldSpec;

/// The fields nested in a field: an object's own, or an array's object items'.
///
/// A pointer and a count, not a `std::span<const FieldSpec>`: `FieldSpec`
/// holds one, so the span would name the type while it is still being
/// declared, and Xcode 15's libc++ instantiates `span::end` there -- pointer
/// arithmetic on an incomplete type -- and refuses to compile (2026-10-08).
class FieldList {
public:
    constexpr FieldList() noexcept = default;

    /// From the constant array that lists them -- the declaration's only form,
    /// implicit so a table names the array as it would a span.
    template <std::size_t N>
    constexpr FieldList(const std::array<FieldSpec, N>& fields) noexcept
        : data_{fields.data()}, size_{N} {}

    [[nodiscard]] constexpr const FieldSpec* begin() const noexcept {
        return data_;
    }

    [[nodiscard]] constexpr const FieldSpec* end() const noexcept;

    [[nodiscard]] constexpr bool empty() const noexcept {
        return size_ == 0;
    }

private:
    const FieldSpec* data_ = nullptr;
    std::size_t size_ = 0;
};

/// One field of a line.
struct FieldSpec {
    std::string_view name;
    /// Its JSON type: `string`, `integer`, `number`, `boolean`, `object`, `array`, or
    /// two of them joined by `|` (`object|null`).
    std::string_view type;
    /// Always present. A field that may be absent is optional -- and absent
    /// is not zero (`usage` when a provider reported none).
    bool required = false;
    std::string_view description;
    /// An object's own fields, or the fields of an array's object items.
    FieldList properties = {};
    /// An array's item type when its items are not objects (`string`).
    std::string_view items = {};
};

constexpr const FieldSpec* FieldList::end() const noexcept {
    return data_ + size_;
}

/// One line type: its `type`, what it is, its fields (beside `type`).
struct LineSpec {
    std::string_view type;
    std::string_view description;
    std::span<const FieldSpec> fields;
};

/// Every event machine mode can write, in the reference's order.
[[nodiscard]] std::span<const LineSpec> machine_events() noexcept;

/// Every line a driven session may read on stdin.
[[nodiscard]] std::span<const LineSpec> machine_inbound() noexcept;

/// The network transport's own events (59b): what `serve`'s relay writes on
/// a paired device's connection beside the child's events -- never on stdio,
/// so a stdio session's `capabilities` does not announce them.
[[nodiscard]] std::span<const LineSpec> machine_network_events() noexcept;

/// The events only a served session writes (59c): `queued`, said by a
/// session whose model calls go through `serve`'s lanes over the model
/// channel. In the schema; announced in `capabilities` only by such a
/// session, so a standalone one announces exactly what it did.
[[nodiscard]] std::span<const LineSpec> machine_channel_events() noexcept;

/// The lines only an attach writes: `task_attached` (59e), before a task's
/// logged lines, and `pipeline_attached` (65c), before a pipeline's. In the
/// schema; announced in no session's `capabilities`, since no session writes
/// them.
[[nodiscard]] std::span<const LineSpec> machine_attach_events() noexcept;

/// The network transport's own lines (59b): what a device sends the relay
/// beside the session's lines, which the relay reads and never writes to the
/// child.
[[nodiscard]] std::span<const LineSpec> machine_network_inbound() noexcept;

/// Device tools' lines the child writes (60b): `tool_request` and
/// `tool_cancel`, each addressed to one connected device. In the schema;
/// announced only by a network session's child (`capabilities.device_tools`).
[[nodiscard]] std::span<const LineSpec> machine_device_events() noexcept;

/// Device tools' lines a device sends (60b): `tools`, `tool_progress` and
/// `tool_result`. Read on both transports; announced in `accepts` only where
/// `device_tools` is.
[[nodiscard]] std::span<const LineSpec> machine_device_inbound() noexcept;

/// The `type`s of `machine_events()`, in order.
[[nodiscard]] std::span<const std::string_view> machine_event_types() noexcept;

/// The `type`s of `machine_inbound()`, in order.
[[nodiscard]] std::span<const std::string_view> machine_inbound_types() noexcept;

/// The capability document's fields (59g): what `apogee __capabilities` and
/// `GET /v1/harness/capabilities` answer -- one read, not a line of the
/// stream, so it is `$defs/capability_document` and neither direction's.
/// Every list is required (`[]` when empty) and every entry an open object.
[[nodiscard]] std::span<const FieldSpec> capability_document_fields() noexcept;

/// A tool definition's fields (60a, `agent::to_json`): `$defs/tool_definition`,
/// which a device's `tools` line carries (60b).
[[nodiscard]] std::span<const FieldSpec> tool_definition_fields() noexcept;

/// The audit log's document (62f), `$defs/audit_document`.
[[nodiscard]] std::span<const FieldSpec> audit_document_fields() noexcept;

/// The declaration as a JSON Schema (draft 2020-12): the root validates one
/// line the child writes -- or, on the network transport (59b), the relay --
/// and `#/$defs/inbound` one line a driver writes. Both transports' lines are
/// in it: every event may carry `seq` and every inbound line `line_id`, the
/// network's numbering and resend id, optional so a stdio stream validates
/// as it did. Each
/// known type is held to its definition, an unknown one only to being an
/// object with a string `type`; every definition admits fields it does not
/// name. Carries `kMachineSchemaVersion` as `x-apogee.schema`, and the
/// capability document as `$defs/capability_document` (59g).
[[nodiscard]] nlohmann::json machine_schema();

}  // namespace apogee::commands
