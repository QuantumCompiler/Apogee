#pragma once

#include <stdexcept>
#include <string>
#include <utility>

/// Typed errors for the harness layer.
///
/// Typed rather than a bare string because callers act differently on them: an
/// unknown backend is a user's typo to report with the list of known names, a
/// provider failure is something a surface may retry or degrade around, and a
/// cancellation is not an error at all in the user's eyes. Collapsing them into
/// one exception type means every call site re-parses a message to tell them
/// apart, which is how error handling rots.
namespace apogee::harness {

/// Base for everything the harness layer throws.
class HarnessError : public std::runtime_error {
public:
    explicit HarnessError(const std::string& message) : std::runtime_error(message) {}
};

/// No backend could serve the requested model.
///
/// Carries the requested name so the surface can name it back to the user
/// alongside what IS configured -- "no backend for 'sonnet'" is only useful
/// with the list of names that would have worked. When the refusal is about a
/// configured backend that could not be started (M26), it carries that
/// backend and the factory's reason too, for a caller that wants them apart
/// from the message.
class NoAvailableBackendError : public HarnessError {
public:
    explicit NoAvailableBackendError(std::string model, const std::string& message);
    NoAvailableBackendError(std::string model, const std::string& message,
                            std::string skipped_backend, std::string reason);

    [[nodiscard]] const std::string& model() const noexcept {
        return model_;
    }

    /// The configured backend the refusal is about, when it could not be
    /// started: the one asked for, or else the default the request fell to.
    /// Empty when neither is one.
    [[nodiscard]] const std::string& skipped_backend() const noexcept {
        return skipped_backend_;
    }

    /// Why `skipped_backend()` could not be started, in the factory's words.
    /// Empty with it.
    [[nodiscard]] const std::string& reason() const noexcept {
        return reason_;
    }

private:
    std::string model_;
    std::string skipped_backend_;
    std::string reason_;
};

/// A backend name was used that is not registered with the harness.
class ProviderNotRegisteredError : public HarnessError {
public:
    explicit ProviderNotRegisteredError(std::string name);

    [[nodiscard]] const std::string& name() const noexcept {
        return name_;
    }

private:
    std::string name_;
};

/// The provider itself failed -- transport error, API rejection, bad response.
///
/// `backend` names the entry that failed, not the model: when two entries share
/// a model name, knowing which one broke is the whole diagnostic.
class ProviderError : public HarnessError {
public:
    ProviderError(std::string backend, const std::string& message);

    [[nodiscard]] const std::string& backend() const noexcept {
        return backend_;
    }

private:
    std::string backend_;
};

/// A request was cancelled through its CancellationToken.
///
/// Distinct from ProviderError on purpose: the user pressed Ctrl-C, and a
/// surface should return quietly rather than report a failure.
class CancelledError : public HarnessError {
public:
    CancelledError();
};

/// A model call was turned away because its lane's line is full, or because
/// the memory it needs did not come free in time (59c): the server is busy,
/// and the call may be tried again. Only a server composes lanes, so a
/// standalone surface never sees one. `backend` is the lane's backend.
class ServerBusyError : public HarnessError {
public:
    ServerBusyError(std::string backend, const std::string& message)
        : HarnessError(message), backend_{std::move(backend)} {}

    [[nodiscard]] const std::string& backend() const noexcept {
        return backend_;
    }

private:
    std::string backend_;
};

/// A model call turned away by a person's allowance (63c): their metered
/// calls for the period are used up, or the backend is not granted them.
/// Only a gate `serve` installs throws it, so a standalone surface never sees
/// one. A door answers `429 allowance_exhausted` with `Retry-After`; a task
/// halts with reason `allowance`. It names the backend and the limit, never
/// where the backend's key came from.
class AllowanceExhaustedError : public HarnessError {
public:
    AllowanceExhaustedError(std::string backend, const std::string& message,
                            long long retry_after_seconds, std::string resets_on)
        : HarnessError(message),
          backend_{std::move(backend)},
          retry_after_seconds_{retry_after_seconds},
          resets_on_{std::move(resets_on)} {}

    [[nodiscard]] const std::string& backend() const noexcept {
        return backend_;
    }

    /// Seconds until the period resets, at least 1.
    [[nodiscard]] long long retry_after_seconds() const noexcept {
        return retry_after_seconds_;
    }

    /// The local calendar day the period resets on, `YYYY-MM-DD`.
    [[nodiscard]] const std::string& resets_on() const noexcept {
        return resets_on_;
    }

private:
    std::string backend_;
    long long retry_after_seconds_ = 1;
    std::string resets_on_;
};

/// The IR could not be built from the given input (bad role, malformed JSON
/// content shape, missing required field).
class InvalidRequestError : public HarnessError {
public:
    explicit InvalidRequestError(const std::string& message) : HarnessError(message) {}
};

}  // namespace apogee::harness
