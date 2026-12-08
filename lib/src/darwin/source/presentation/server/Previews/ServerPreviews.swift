#if DEBUG
import BusinessServer
import Foundation

/// The Apogee Server window's view-model for its previews (ADR 0004), over
/// the documents `scripts/refresh-server-fixtures.sh` recorded from a real
/// binary into tests/business/server/Fixtures/ (the installed service's by
/// hand, since recording one would install it): nothing starts the binary.
@MainActor
enum ServerPreview {
    /// The worlds the previews draw.
    enum World {
        /// Serving, as a background service launchd keeps.
        case running
        /// Stopped, its record left by a server that did not stop cleanly.
        case stopped
        /// A `serve.session_ttl` change waiting for a restart.
        case pending
        /// An `apogee` from before `serve status`.
        case older
        /// Served when the window opened, and no longer.
        case gone
    }

    static let running = #"{"running":true,"schema":1,"servers":[{"drift":[],"live":{"backends":[{"default":true,"name":"actor","state":"nothing_to_load"}],"connections":{"in_flight":1,"open":1},"instance":"41b28fbd48e23c8a0bb3bc88847606f9","jobs":{"running":0},"sessions":{"live":0},"started":"2026-12-08T08:55:34Z","uptime_seconds":0,"version":"0.2.4"},"problem":null,"record":{"address":{"host":"127.0.0.1","loopback":true,"port":64661,"scheme":"http","url":"http://127.0.0.1:64661"},"admin":{"token_file":"/Users/someone/.apogee/config/admin-token","url":"http://127.0.0.1:64661/v1/admin"},"backends":{"default":"actor","served":["actor"]},"channel":"release","config":"/Users/someone/.apogee/config/config.json","file":"/Users/someone/.apogee/config/servers/35279.json","flags":{"all_backends":false,"allow_remote":false,"bind":"127.0.0.1","cloud_parallel":4,"default":"actor","devices_only":false,"ignore_timeout":false,"max_sessions":16,"model":"","openai_door":true,"port":64661,"port_requested":0,"preload":false,"queue_limit":16,"rag":"","rag_limit":4,"rag_source":"off","rerank":"","retriever":"auto","search":false,"served":["actor"],"session_ttl":60,"sources":{"allow_remote":"default","bind":"flag","devices_only":"default","openai_door":"default","port":"flag","session_ttl":"default","tls":"default","tls_cert":"default","tls_key":"default","tools":"default"},"tls":"auto","tools":false,"verbose":false,"workspaces":[]},"hangup_reloads":true,"instance":"41b28fbd48e23c8a0bb3bc88847606f9","last_reload":null,"managed_by":null,"pid":35279,"schema":1,"snapshot":"264f68f5797a4686","started":"2026-12-08T08:55:34Z","version":"0.2.4"},"served":{"allowed_hosts":[],"backends":[{"api_key_set":false,"default":true,"model":"/Users/someone/.apogee/actor.json","name":"actor","type":"mock"}],"default":"actor","flags":{"all_backends":false,"allow_remote":false,"bind":"127.0.0.1","cloud_parallel":4,"default":"actor","devices_only":false,"ignore_timeout":false,"max_sessions":16,"model":"","openai_door":true,"port":0,"port_requested":0,"preload":false,"queue_limit":16,"rag":"","rag_limit":4,"rag_source":"off","rerank":"","retriever":"auto","search":false,"served":["actor"],"session_ttl":60,"sources":{"allow_remote":"default","bind":"flag","devices_only":"default","openai_door":"default","port":"flag","session_ttl":"default","tls":"default","tls_cert":"default","tls_key":"default","tools":"default"},"tls":"auto","tools":false,"verbose":false,"workspaces":[]},"mcp_servers":[],"permissions":{"delete_file":"ask","delete_note":"ask","edit_file":"ask","run_command":"ask","write_file":"ask","write_note":"ask"},"rag":"","roles":{"default_embedding":{"backend":"actor","from":"default"},"default_extraction":{"backend":"actor","from":"default"},"default_transcription":{"backend":"actor","from":"default"},"default_utility":{"backend":"actor","from":"default"},"default_vision":{"backend":"actor","from":"default"}},"snapshot":"264f68f5797a4686","suite":"","tools":0,"unavailable":{}},"state":"running"}],"unreadable":[]}"#
    static let stale = #"{"running":false,"schema":1,"servers":[{"drift":null,"live":null,"problem":"pid 35279 is not running -- its record was left by a server that did not stop cleanly","record":{"address":{"host":"127.0.0.1","loopback":true,"port":64661,"scheme":"http","url":"http://127.0.0.1:64661"},"admin":{"token_file":"/Users/someone/.apogee/config/admin-token","url":"http://127.0.0.1:64661/v1/admin"},"backends":{"default":"actor","served":["actor"]},"channel":"release","config":"/Users/someone/.apogee/config/config.json","file":"/Users/someone/.apogee/config/servers/35279.json","flags":{"all_backends":false,"allow_remote":false,"bind":"127.0.0.1","cloud_parallel":4,"default":"actor","devices_only":false,"ignore_timeout":false,"max_sessions":16,"model":"","openai_door":true,"port":64661,"port_requested":0,"preload":false,"queue_limit":16,"rag":"","rag_limit":4,"rag_source":"off","rerank":"","retriever":"auto","search":false,"served":["actor"],"session_ttl":60,"sources":{"allow_remote":"default","bind":"flag","devices_only":"default","openai_door":"default","port":"flag","session_ttl":"default","tls":"default","tls_cert":"default","tls_key":"default","tools":"default"},"tls":"auto","tools":false,"verbose":false,"workspaces":[]},"hangup_reloads":true,"instance":"41b28fbd48e23c8a0bb3bc88847606f9","last_reload":{"applied":[],"at":"2026-12-08T08:55:35Z","held_by_flag":[],"needs_restart":["serve.session_ttl"],"refused":null,"trigger":"cli"},"managed_by":null,"pid":35279,"schema":1,"snapshot":"056a70280364078f","started":"2026-12-08T08:55:34Z","version":"0.2.4"},"served":null,"state":"stale"}],"unreadable":[]}"#
    static let drift = #"{"running":true,"schema":1,"servers":[{"drift":[{"field":"serve.session_ttl","on_disk":5,"served":60,"status":"restart","why":"serve reads how clients connect when it starts -- stop and start serve"}],"live":{"backends":[{"default":true,"name":"actor","state":"nothing_to_load"}],"connections":{"in_flight":1,"open":1},"instance":"41b28fbd48e23c8a0bb3bc88847606f9","jobs":{"running":0},"sessions":{"live":0},"started":"2026-12-08T08:55:34Z","uptime_seconds":0,"version":"0.2.4"},"problem":null,"record":{"address":{"host":"127.0.0.1","loopback":true,"port":64661,"scheme":"http","url":"http://127.0.0.1:64661"},"admin":{"token_file":"/Users/someone/.apogee/config/admin-token","url":"http://127.0.0.1:64661/v1/admin"},"backends":{"default":"actor","served":["actor"]},"channel":"release","config":"/Users/someone/.apogee/config/config.json","file":"/Users/someone/.apogee/config/servers/35279.json","flags":{"all_backends":false,"allow_remote":false,"bind":"127.0.0.1","cloud_parallel":4,"default":"actor","devices_only":false,"ignore_timeout":false,"max_sessions":16,"model":"","openai_door":true,"port":64661,"port_requested":0,"preload":false,"queue_limit":16,"rag":"","rag_limit":4,"rag_source":"off","rerank":"","retriever":"auto","search":false,"served":["actor"],"session_ttl":60,"sources":{"allow_remote":"default","bind":"flag","devices_only":"default","openai_door":"default","port":"flag","session_ttl":"default","tls":"default","tls_cert":"default","tls_key":"default","tools":"default"},"tls":"auto","tools":false,"verbose":false,"workspaces":[]},"hangup_reloads":true,"instance":"41b28fbd48e23c8a0bb3bc88847606f9","last_reload":{"applied":[],"at":"2026-12-08T08:55:35Z","held_by_flag":[],"needs_restart":["serve.session_ttl"],"refused":null,"trigger":"cli"},"managed_by":null,"pid":35279,"schema":1,"snapshot":"056a70280364078f","started":"2026-12-08T08:55:34Z","version":"0.2.4"},"served":{"allowed_hosts":[],"backends":[{"api_key_set":false,"default":true,"model":"/Users/someone/.apogee/actor.json","name":"actor","type":"mock"}],"default":"actor","flags":{"all_backends":false,"allow_remote":false,"bind":"127.0.0.1","cloud_parallel":4,"default":"actor","devices_only":false,"ignore_timeout":false,"max_sessions":16,"model":"","openai_door":true,"port":64661,"port_requested":0,"preload":false,"queue_limit":16,"rag":"","rag_limit":4,"rag_source":"off","rerank":"","retriever":"auto","search":false,"served":["actor"],"session_ttl":60,"sources":{"allow_remote":"default","bind":"flag","devices_only":"default","openai_door":"default","port":"flag","session_ttl":"default","tls":"default","tls_cert":"default","tls_key":"default","tools":"default"},"tls":"auto","tools":false,"verbose":false,"workspaces":[]},"mcp_servers":[],"permissions":{"delete_file":"ask","delete_note":"ask","edit_file":"ask","run_command":"ask","write_file":"ask","write_note":"ask"},"rag":"","roles":{"default_embedding":{"backend":"actor","from":"default"},"default_extraction":{"backend":"actor","from":"default"},"default_transcription":{"backend":"actor","from":"default"},"default_utility":{"backend":"actor","from":"default"},"default_vision":{"backend":"actor","from":"default"}},"snapshot":"056a70280364078f","suite":"","tools":0,"unavailable":{}},"state":"running"}],"unreadable":[]}"#
    static let none = #"{"running":false,"schema":1,"servers":[],"unreadable":[]}"#
    static let serviceRunning = #"{"address":"http://127.0.0.1:8080","binary":"/Users/someone/.local/bin/apogee","channel":"release","enabled":true,"installed":true,"label":"com.quantumcompiler.apogee.serve","last_exit":null,"loaded":true,"log":"/Users/someone/.apogee/logs/serve.log","log_tail":[],"object":"serve.service","pid":4127,"plist":"/Users/someone/Library/LaunchAgents/com.quantumcompiler.apogee.serve.plist","problems":[],"root":"/Users/someone/.apogee","running":true,"schema":1,"started":"2026-12-08T08:30:00Z","started_by_service":true,"starts":"at login, not at boot: a Mac that must serve after a power cut needs automatic login","state":"running","supported":true,"version_installed":"0.2.4","version_running":"0.2.4"}"#
    static let serviceStopped = #"{"address":null,"binary":"/Users/someone/.local/bin/apogee","channel":"release","enabled":false,"installed":true,"label":"com.quantumcompiler.apogee.serve","last_exit":0,"loaded":false,"log":"/Users/someone/.apogee/logs/serve.log","log_tail":[],"object":"serve.service","pid":null,"plist":"/Users/someone/Library/LaunchAgents/com.quantumcompiler.apogee.serve.plist","problems":[],"root":"/Users/someone/.apogee","running":false,"schema":1,"started":null,"started_by_service":false,"starts":"at login, not at boot: a Mac that must serve after a power cut needs automatic login","state":"not running","supported":true,"version_installed":"0.2.4","version_running":null}"#
    static let serviceAbsent = #"{"address":null,"binary":"/Users/someone/.local/bin/apogee","channel":"release","enabled":false,"installed":false,"label":"com.quantumcompiler.apogee.serve","last_exit":null,"loaded":false,"log":"/Users/someone/.apogee/logs/serve.log","log_tail":[],"object":"serve.service","pid":null,"plist":"/Users/someone/Library/LaunchAgents/com.quantumcompiler.apogee.serve.plist","problems":[],"root":"/Users/someone/.apogee","running":false,"schema":1,"started":null,"started_by_service":false,"starts":"at login, not at boot: a Mac that must serve after a power cut needs automatic login","state":null,"supported":true,"version_installed":"0.2.4","version_running":null}"#
    static let defaults = #"{"key":"serve","source":{"allow_remote":"default","bind":"default","devices_only":"default","openai_door":"default","port":"default","session_ttl":"default","tls":"default","tls_cert":"default","tls_key":"default","tools":"default"},"value":{"allow_remote":false,"bind":"127.0.0.1","devices_only":false,"openai_door":true,"port":8080,"session_ttl":60,"tls":"auto","tls_cert":null,"tls_key":null,"tools":false}}"#
    static let set = #"{"key":"serve","source":{"allow_remote":"default","bind":"default","devices_only":"default","openai_door":"default","port":"default","session_ttl":"config","tls":"default","tls_cert":"default","tls_key":"default","tools":"default"},"value":{"allow_remote":false,"bind":"127.0.0.1","devices_only":false,"openai_door":true,"port":8080,"session_ttl":5,"tls":"auto","tls_cert":null,"tls_key":null,"tools":false}}"#
    static let olderRefusal = "The following arguments were not expected: status\nRun with --help for more information."

    static func reads(status: String, service: String, settings: String) -> [[String]: String] {
        [ServerVerbs.status: status, ServerVerbs.service: service, ServerVerbs.settings: settings]
    }

    static func runner(_ world: World) -> PreviewRunner {
        switch world {
        case .running, .gone: PreviewRunner(reads: reads(status: running, service: serviceRunning, settings: defaults))
        case .stopped: PreviewRunner(reads: reads(status: stale, service: serviceStopped, settings: defaults))
        case .pending: PreviewRunner(reads: reads(status: drift, service: serviceRunning, settings: set))
        case .older:
            PreviewRunner(refused: [
                ServerVerbs.status: (109, olderRefusal), ServerVerbs.service: (109, olderRefusal),
                ServerVerbs.settings: (109, olderRefusal),
            ])
        }
    }

    /// The window in `world`, opened -- its reads made from the documents,
    /// its poll too slow to run while the preview shows.
    static func window(_ world: World) -> ServerWindowViewModel {
        let runner = runner(world)
        let model = ServerWindowViewModel(runner: runner, interval: .seconds(3600))
        model.locate = { LocalBinary(url: previewBinary, versionLine: "apogee 0.2.4 (release)", identity: "preview") }
        Task {
            await model.refreshOffer()
            await model.opened()
            if world == .gone {
                runner.reads.withLock { $0 = reads(status: none, service: serviceAbsent, settings: defaults) }
                await model.refreshOffer()
            }
        }
        return model
    }
}
#endif
