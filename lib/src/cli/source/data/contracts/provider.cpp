#include "contracts/provider.h"

#include <mutex>
#include <utility>

namespace apogee::harness {

ChatResponse LLMProvider::complete(const ChatRequest& request,
                                   const CancellationToken& cancellation) {
    // The default is exactly "chat with whatever you were given". A provider
    // with a genuinely cheaper single-turn endpoint overrides this; most do
    // not, and duplicating the call in each of them would only create places
    // for the two paths to drift.
    return chat(request, cancellation);
}

namespace {

struct GateSlot {
    std::shared_ptr<CallGate> gate;
    bool set = false;
};

thread_local GateSlot g_thread_gate;

std::mutex& process_gate_mutex() {
    static std::mutex mutex;
    return mutex;
}

std::shared_ptr<CallGate>& process_gate() {
    static std::shared_ptr<CallGate> gate;
    return gate;
}

}  // namespace

CallGateScope::CallGateScope(std::shared_ptr<CallGate> gate)
    : previous_{std::move(g_thread_gate.gate)}, had_previous_{g_thread_gate.set} {
    g_thread_gate.gate = std::move(gate);
    g_thread_gate.set = true;
}

CallGateScope::~CallGateScope() {
    g_thread_gate.gate = std::move(previous_);
    g_thread_gate.set = had_previous_;
}

std::shared_ptr<CallGate> scoped_call_gate() {
    if (g_thread_gate.set) {
        return g_thread_gate.gate;
    }
    const std::lock_guard lock{process_gate_mutex()};
    return process_gate();
}

void set_process_call_gate(std::shared_ptr<CallGate> gate) {
    const std::lock_guard lock{process_gate_mutex()};
    process_gate() = std::move(gate);
}

}  // namespace apogee::harness
