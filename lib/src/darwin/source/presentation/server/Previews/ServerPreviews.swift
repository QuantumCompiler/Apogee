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
    enum World: Equatable {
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
        /// Devices (10d): two paired, one marked, a code waiting.
        case devices
        /// Nothing paired.
        case devicesEmpty
        /// A binary without 62g's mark.
        case devicesUnmarked
        /// An `apogee` from before `devices`.
        case devicesOlder
        /// Apps (10d): two paired, one asking for more.
        case apps
        /// An app's code waiting.
        case appsWaiting
        case appsEmpty
        case appsOlder
        /// Activity (10e): an app queued, a device answering, one revoked, the folded unpaired.
        case activity
        /// Activity as recorded: the admin token, an unpaired caller refused, a device answered.
        case activityRecorded
        case activityIdle
        /// `serve activity` with no server running: the CLI's refusal.
        case activityNoServer
        /// An `apogee` from before `serve activity`.
        case activityOlder
        /// Audit (10e): everything recorded, newest first.
        case audit
        /// Filtered to the devices.
        case auditDevices
        case auditEmpty
        /// An `apogee` from before `audit`.
        case auditOlder
        /// People (10c): the owner alone.
        case peopleOwner
        /// A household: the owner, bob (Family, edited, the household key),
        /// carol (Limited), dave (Family, edited) and erin (Family).
        case people
        /// A small team: the owner and eight members on Full.
        case peopleTeam
        /// An `apogee` from before `people`.
        case peopleOlder
        /// `people list` failed.
        case peopleFailed
        /// A member's page, by name, in the household.
        case member(String)
        /// bob's page, his household key at its limit.
        case memberAtLimit
        /// bob's page against an apogee without grants and task limits.
        case memberOlderParts

        /// The place the world opens on.
        var place: String {
            switch self {
            case .devices, .devicesEmpty, .devicesUnmarked, .devicesOlder: "devices"
            case .apps, .appsWaiting, .appsEmpty, .appsOlder: "apps"
            case .activity, .activityRecorded, .activityIdle, .activityNoServer, .activityOlder: "activity"
            case .audit, .auditDevices, .auditEmpty, .auditOlder: "audit"
            case .peopleOwner, .people, .peopleTeam, .peopleOlder, .peopleFailed, .member, .memberAtLimit, .memberOlderParts: "people"
            default: "server"
            }
        }
    }

    /// The pairing sheet's states.
    enum Pairing {
        case waiting, paired, older
    }

    // Activity's and Audit's documents (10e), as refresh-server-fixtures.sh
    // recorded them -- the busy and idle activity by hand.
    static let activityRecorded = #"{"object":"activity","rows":[{"addresses":["127.0.0.1"],"backends":[],"connected":true,"connected_since":"2026-12-08T09:53:02Z","in_flight":[],"key":"admin","kind":"admin","last_seen":"2026-12-08T09:53:02Z","name":null,"requests":{"cancelled":0,"failed":0,"ok":2,"refused":0},"revoked":false,"sessions":[],"tools":{}},{"addresses":["127.0.0.1"],"backends":[],"connected":true,"connected_since":"2026-12-08T09:53:02Z","in_flight":[],"key":"anonymous:127.0.0.1","kind":"anonymous","last_seen":"2026-12-08T09:53:02Z","name":null,"requests":{"cancelled":0,"failed":0,"ok":0,"refused":1},"revoked":false,"sessions":[],"tools":{}},{"addresses":["127.0.0.1"],"backends":[{"completion_tokens":0,"estimated":{"completion_tokens":2,"prompt_tokens":4},"last_used":"2026-12-08T09:53:02Z","name":"actor","prompt_tokens":0,"requests":2}],"connected":true,"connected_since":"2026-12-08T09:53:02Z","in_flight":[],"key":"device:Sam's iPhone","kind":"device","last_seen":"2026-12-08T09:53:02Z","name":"Sam's iPhone","requests":{"cancelled":0,"failed":0,"ok":2,"refused":0},"revoked":false,"sessions":[],"tools":{}}],"since":"2026-12-08T09:53:01Z","window_seconds":300}"#
    static let activityBusy = #"{"object":"activity","rows":[{"addresses":["192.0.2.7"],"backends":[{"completion_tokens":610,"estimated":{"completion_tokens":0,"prompt_tokens":0},"last_used":"2026-12-08T09:27:40Z","name":"actor","prompt_tokens":2400,"requests":5}],"connected":true,"connected_since":"2026-12-08T09:20:02Z","in_flight":[{"backend":"actor","method":"POST","place":2,"route":"/v1/chat/completions","session_id":null,"started":"2026-12-08T09:27:58Z","state":"queued"}],"key":"app:Shortcuts","kind":"app","last_seen":"2026-12-08T09:27:40Z","name":"Shortcuts","requests":{"cancelled":0,"failed":0,"ok":5,"refused":1},"revoked":false,"sessions":[],"tools":{}},{"addresses":["192.0.2.5"],"backends":[{"completion_tokens":0,"estimated":{"completion_tokens":340,"prompt_tokens":1812},"last_used":"2026-12-08T09:27:40Z","name":"actor","prompt_tokens":0,"requests":9}],"connected":true,"connected_since":"2026-12-08T09:10:02Z","in_flight":[{"backend":"actor","method":"POST","route":"/v1/sessions/{id}/messages","session_id":"20261208-091002-0001","started":"2026-12-08T09:27:41Z","state":"running"},{"backend":null,"method":"GET","route":"/v1/harness/machine","session_id":null,"started":"2026-12-08T09:10:02Z","state":"attached"}],"key":"device:Sam's iPhone","kind":"device","last_seen":"2026-12-08T09:27:40Z","name":"Sam's iPhone","requests":{"cancelled":2,"failed":1,"ok":9,"refused":0},"revoked":false,"sessions":[{"backend":"actor","last_active":"2026-12-08T09:27:40Z","session_id":"20261208-091002-0001","state":"running","turns":3}],"tools":{"read_file":3}},{"addresses":["192.0.2.9"],"backends":[],"connected":false,"connected_since":null,"in_flight":[],"key":"device:Old iPad","kind":"device","last_seen":"2026-12-08T09:01:12Z","name":"Old iPad","requests":{"cancelled":0,"failed":0,"ok":1,"refused":0},"revoked":true,"sessions":[],"tools":{}},{"addresses":["192.0.2.30","192.0.2.31"],"backends":[],"connected":false,"connected_since":null,"folded":2,"in_flight":[],"key":"anonymous (others)","kind":"anonymous","last_seen":"2026-12-08T09:05:00Z","name":null,"requests":{"cancelled":0,"failed":0,"ok":0,"refused":14},"revoked":false,"sessions":[],"tools":{}}],"since":"2026-12-08T08:55:34Z","window_seconds":300}"#
    static let activityIdle = #"{"object":"activity","rows":[],"since":"2026-12-08T08:55:34Z","window_seconds":300}"#
    static let activityNone = #"apogee serve activity: no server is running for this install (/Users/someone/.apogee/config)"#
    static let auditList = #"{"entries":[{"action":"POST /v1/admin/reload","actor":{"kind":"admin","peer":"127.0.0.1","person":"owner"},"door":"admin","outcome":"ok","status":200,"target":[],"time":"2026-12-08T09:53:02.411Z","v":1},{"action":"config set","actor":{"kind":"local","person":"owner","user":"someone","via":"pipe"},"door":"cli","outcome":"ok","target":["serve.session_ttl"],"time":"2026-12-08T09:53:02.407Z","v":1},{"action":"GET /v1/admin/activity","actor":{"kind":"unknown","peer":"127.0.0.1"},"door":"admin","outcome":"refused","reason":"authentication_error","status":401,"target":[],"time":"2026-12-08T09:53:02.373Z","v":1},{"action":"POST /v1/chat/completions","actor":{"kind":"device","name":"Sam's iPhone","peer":"127.0.0.1","person":"owner","person_name":"Owner"},"backend":"actor","door":"inference","outcome":"ok","status":200,"target":[],"time":"2026-12-08T09:53:02.366Z","tokens":{"completion":1,"estimated":true,"prompt":2},"v":1},{"action":"POST /v1/chat/completions","actor":{"kind":"device","name":"Sam's iPhone","peer":"127.0.0.1","person":"owner","person_name":"Owner"},"backend":"actor","door":"inference","outcome":"ok","status":200,"target":[],"time":"2026-12-08T09:53:02.358Z","tokens":{"completion":1,"estimated":true,"prompt":2},"v":1},{"action":"POST /v1/admin/reload","actor":{"kind":"admin","peer":"127.0.0.1","person":"owner"},"door":"admin","outcome":"ok","status":200,"target":[],"time":"2026-12-08T09:53:02.315Z","v":1},{"action":"devices pending cancel","actor":{"kind":"local","person":"owner","user":"someone","via":"pipe"},"detail":{"id":"589c23b0","kind":"app","registry":"pairing cancelled"},"door":"cli","outcome":"ok","target":["Raycast"],"time":"2026-12-08T09:53:01.542Z","v":1},{"action":"apps pair","actor":{"kind":"local","person":"owner","user":"someone","via":"machine"},"detail":{"id":"589c23b0","kind":"app","registry":"pairing minted"},"door":"cli","outcome":"ok","target":["Raycast"],"time":"2026-12-08T09:53:01.487Z","v":1},{"action":"devices pair","actor":{"kind":"local","person":"owner","user":"someone","via":"machine"},"detail":{"id":"8aa4aea8","kind":"device","registry":"pairing minted"},"door":"cli","outcome":"ok","target":["Work Mac"],"time":"2026-12-08T09:53:01.395Z","v":1},{"action":"devices admin","actor":{"kind":"local","person":"owner","user":"someone","via":"pipe"},"detail":{"kind":"device","registry":"admin on"},"door":"cli","outcome":"ok","target":["iPad"],"time":"2026-12-08T09:53:01.383Z","v":1},{"action":"apps pair","actor":{"kind":"local","person":"owner","user":"someone","via":"pipe"},"detail":{"kind":"app","registry":"paired"},"door":"cli","outcome":"ok","target":["Notes"],"time":"2026-12-08T09:53:01.371Z","v":1},{"action":"apps pair","actor":{"kind":"local","person":"owner","user":"someone","via":"pipe"},"detail":{"kind":"app","registry":"paired"},"door":"cli","outcome":"ok","target":["Shortcuts"],"time":"2026-12-08T09:53:01.359Z","v":1},{"action":"devices pair","actor":{"kind":"local","person":"owner","user":"someone","via":"pipe"},"detail":{"kind":"device","registry":"paired"},"door":"cli","outcome":"ok","target":["iPad"],"time":"2026-12-08T09:53:01.348Z","v":1},{"action":"devices pair","actor":{"kind":"local","person":"owner","user":"someone","via":"pipe"},"detail":{"kind":"device","registry":"paired"},"door":"cli","outcome":"ok","target":["Sam's iPhone"],"time":"2026-12-08T09:53:01.337Z","v":1},{"action":"config add-backend","actor":{"kind":"local","person":"owner","user":"someone","via":"pipe"},"detail":{"default":"actor"},"door":"cli","outcome":"ok","target":["models.default","backends.actor"],"time":"2026-12-08T09:53:00.945Z","v":1}],"keep_days":90,"newest":"2026-12-08","object":"audit","oldest":"2026-12-08","skipped":0,"truncated":false}"#
    static let auditDevices = #"{"entries":[{"action":"POST /v1/chat/completions","actor":{"kind":"device","name":"Sam's iPhone","peer":"127.0.0.1","person":"owner","person_name":"Owner"},"backend":"actor","door":"inference","outcome":"ok","status":200,"target":[],"time":"2026-12-08T09:53:02.366Z","tokens":{"completion":1,"estimated":true,"prompt":2},"v":1},{"action":"POST /v1/chat/completions","actor":{"kind":"device","name":"Sam's iPhone","peer":"127.0.0.1","person":"owner","person_name":"Owner"},"backend":"actor","door":"inference","outcome":"ok","status":200,"target":[],"time":"2026-12-08T09:53:02.358Z","tokens":{"completion":1,"estimated":true,"prompt":2},"v":1}],"keep_days":90,"newest":"2026-12-08","object":"audit","oldest":"2026-12-08","skipped":0,"truncated":false}"#
    static let auditEmpty = #"{"entries":[],"keep_days":90,"newest":null,"object":"audit","oldest":null,"skipped":0,"truncated":false}"#

    static func activityRunner(activity: String? = nil, audit: String = auditList, refused: [[String]: (Int32, String)] = [:]) -> PreviewRunner {
        var documents = reads(status: running, service: serviceRunning, settings: defaults)
        documents[ServerVerbs.audit()] = audit
        documents[ServerVerbs.audit(AuditFilter(who: .device))] = auditDevices
        if let activity { documents[ServerVerbs.activity] = activity }
        return PreviewRunner(reads: documents, refused: refused)
    }

    // Devices and Apps' documents (10d), as refresh-server-fixtures.sh recorded
    // them; the offer's code and secret the one marked placeholder.
    static let devicesList = #"{"data":[{"admin":false,"kind":"script","last_seen":"2026-12-08T09:26:05Z","name":"Sam's iPhone","object":"device","paired_at":"2026-12-08T09:26:05Z","person":{"id":null,"name":"Owner","owner":true}},{"admin":true,"admin_since":"2026-12-08T09:26:05Z","kind":"script","last_seen":"2026-12-08T09:26:05Z","name":"iPad","object":"device","paired_at":"2026-12-08T09:26:05Z","person":{"id":null,"name":"Owner","owner":true}},{"device":"Sam's iPhone","kind":"app","last_seen":"2026-12-08T09:26:05Z","name":"Shortcuts","object":"device","paired_at":"2026-12-08T09:26:05Z","person":{"id":null,"name":"Owner","owner":true},"scope":{"backends":["actor"],"collections":[],"commands":[],"tasks":[],"tools":["client","read"]}},{"device":"this machine","kind":"app","last_seen":"2026-12-08T09:26:05Z","name":"Notes","object":"device","paired_at":"2026-12-08T09:26:05Z","person":{"id":null,"name":"Owner","owner":true},"scope":{"backends":["actor"],"collections":["notes"],"commands":[],"tasks":["goal"],"tools":["client"]}}],"object":"list","pending":[{"attempts_left":5,"created":"2026-12-08T09:26:05Z","expires":"2026-12-08T09:36:05Z","id":"cd692d4f","kind":"device","name":"Work Mac","object":"pairing","on":null,"paired_as":null,"person":null,"scope":null,"state":"waiting"}]}"#
    /// The same rows as a binary before 62g printed them: no mark.
    static let devicesUnmarkedList = #"{"data":[{"kind":"script","last_seen":"2026-12-08T09:26:05Z","name":"Sam's iPhone","object":"device","paired_at":"2026-12-08T09:26:05Z"},{"kind":"script","last_seen":"2026-12-08T09:26:05Z","name":"iPad","object":"device","paired_at":"2026-12-08T09:26:05Z"}],"object":"list"}"#
    static let emptyList = #"{"data":[],"object":"list","pending":[]}"#
    static let appsList = #"{"data":[{"asks_for":{"backends":[],"collections":[],"commands":["models list"],"tasks":[],"tools":["outbound"]},"device":"Sam's iPhone","kind":"app","last_seen":"2026-12-08T09:26:05Z","name":"Shortcuts","object":"app","paired_at":"2026-12-08T09:26:05Z","person":{"id":null,"name":"Owner","owner":true},"requested":{"backends":["actor"],"collections":[],"commands":["models list"],"tasks":[],"tools":["client","read","outbound"]},"scope":{"backends":["actor"],"collections":[],"commands":[],"tasks":[],"tools":["client","read"]}},{"asks_for":{"backends":[],"collections":[],"commands":[],"tasks":[],"tools":[]},"device":"this machine","kind":"app","last_seen":"2026-12-08T09:26:05Z","name":"Notes","object":"app","paired_at":"2026-12-08T09:26:05Z","person":{"id":null,"name":"Owner","owner":true},"requested":null,"scope":{"backends":["actor"],"collections":["notes"],"commands":[],"tasks":["goal"],"tools":["client"]}}],"object":"list","pending":[]}"#
    static let appsWaitingList = #"{"data":[{"asks_for":{"backends":[],"collections":[],"commands":[],"tasks":[],"tools":[]},"device":"Sam's iPhone","kind":"app","last_seen":"2026-12-08T09:26:05Z","name":"Shortcuts","object":"app","paired_at":"2026-12-08T09:26:05Z","person":{"id":null,"name":"Owner","owner":true},"requested":null,"scope":{"backends":["actor"],"collections":[],"commands":[],"tasks":[],"tools":["client","read"]}}],"object":"list","pending":[{"attempts_left":5,"created":"2026-12-08T09:26:05Z","expires":"2026-12-08T09:36:05Z","id":"3b87a6e4","kind":"app","name":"Raycast","object":"pairing","on":"this machine","paired_as":null,"person":null,"scope":{"backends":["actor"],"collections":[],"commands":[],"tasks":[],"tools":["client","edit"]},"state":"waiting"}]}"#
    static let pairOffer = #"{"addresses":["192.0.2.10","192.0.2.11"],"code":"FIXTR-PLACE","expires":"2026-12-08T09:36:05Z","expires_at":"2026-12-08T09:36:05Z","name":"Work Mac","object":"device.pairing_offer","pending":{"attempts_left":5,"created":"2026-12-08T09:26:05Z","expires":"2026-12-08T09:36:05Z","id":"cd692d4f","kind":"device","name":"Work Mac","object":"pairing","on":null,"paired_as":null,"person":null,"scope":null,"state":"waiting"},"pin":"sha256//kiKNSDT92KO7i+qF8bGzGyy13SNBq5Ip5gvn419UfCI=","port":8080,"qr_payload":"{"addresses":["192.0.2.10","192.0.2.11"],"apogee_pair":1,"pin":"sha256//kiKNSDT92KO7i+qF8bGzGyy13SNBq5Ip5gvn419UfCI=","port":8080,"secret":"FIXTUREPLACEHOLDERSECRET00"}","secret":"FIXTUREPLACEHOLDERSECRET00"}"#
    /// The QR code's payload: the offer's, the secret the placeholder.
    static let pairPayload = #"{"addresses":["192.0.2.10","192.0.2.11"],"apogee_pair":1,"pin":"sha256//kiKNSDT92KO7i+qF8bGzGyy13SNBq5Ip5gvn419UfCI=","port":8080,"secret":"FIXTUREPLACEHOLDERSECRET00"}"#
    static let pendingWaiting = #"{"data":[{"attempts_left":5,"created":"2026-12-08T09:26:05Z","expires":"2026-12-08T09:36:05Z","id":"cd692d4f","kind":"device","name":"Work Mac","object":"pairing","on":null,"paired_as":null,"person":null,"scope":null,"state":"waiting"}],"object":"list"}"#
    static let pendingRedeemed = #"{"data":[{"attempts_left":5,"created":"2026-12-08T09:26:05Z","expires":"2026-12-08T09:36:05Z","id":"cd692d4f","kind":"device","name":"Work Mac","object":"pairing","on":null,"paired_as":"Work Mac","person":null,"scope":null,"state":"redeemed"}],"object":"list"}"#
    /// Two minutes after the code was minted: the clock the previews draw by.
    nonisolated static let now = PairingTicket.time("2026-12-08T09:28:05Z")!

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
        case .devices: devicesRunner(devices: devicesList, apps: appsList)
        case .devicesEmpty: devicesRunner(devices: emptyList, apps: emptyList)
        case .devicesUnmarked:
            PreviewRunner(
                reads: reads(status: running, service: serviceRunning, settings: defaults).merging(
                    [ServerVerbs.devices: devicesUnmarkedList, ServerVerbs.apps: emptyList], uniquingKeysWith: { $1 }),
                completions: ["serve": "reload\nservice\nstatus\n", "devices": "pair\nlist\nrevoke\n", "apps": "pair\nlist\nscope\nrevoke\n"])
        case .apps: devicesRunner(devices: devicesList, apps: appsList)
        case .appsWaiting: devicesRunner(devices: devicesList, apps: appsWaitingList)
        case .appsEmpty: devicesRunner(devices: emptyList, apps: emptyList)
        case .activity: activityRunner(activity: activityBusy)
        case .activityRecorded: activityRunner(activity: activityRecorded)
        case .activityIdle: activityRunner(activity: activityIdle)
        case .activityNoServer: activityRunner(refused: [ServerVerbs.activity: (1, activityNone)])
        case .activityOlder:
            PreviewRunner(
                reads: reads(status: running, service: serviceRunning, settings: defaults), completions: ["serve": "reload\nservice\nstatus\n"])
        case .audit, .auditDevices: activityRunner()
        case .auditEmpty: activityRunner(audit: auditEmpty)
        case .auditOlder: activityRunner(refused: [ServerVerbs.audit(): (109, auditRefusal)])
        case .peopleOwner: peopleRunner(list: peopleOwnerList, usage: usageOwner)
        case .people, .member: peopleRunner(list: peopleList, usage: usageAll)
        case .peopleTeam: peopleRunner(list: peopleTeamList, usage: usageOwner)
        case .memberAtLimit: peopleRunner(list: peopleList, usage: usageAll, bob: usageBobAtLimit)
        case .memberOlderParts:
            peopleRunner(
                list: peopleList, usage: usageAll, tasks: false,
                completions: ["serve": "activity\nreload\nservice\nstatus\n", "people": "add\nlist\nrename\nremove\naccess\n"])
        case .peopleOlder: activityRunner(refused: [PeopleVerbs.list: (109, peopleOlderRefusal)])
        case .peopleFailed:
            activityRunner(refused: [PeopleVerbs.list: (1, "apogee people: people.json is not one this apogee reads -- it holds no members until it is mended")])
        case .devicesOlder, .appsOlder:
            PreviewRunner(
                reads: reads(status: running, service: serviceRunning, settings: defaults),
                refused: [ServerVerbs.devices: (109, devicesRefusal), ServerVerbs.apps: (109, appsRefusal)],
                completions: ["serve": "reload\nservice\nstatus\n"])
        }
    }

    static let devicesRefusal = "The following arguments were not expected: devices\nRun with --help for more information."
    static let auditRefusal = "The following arguments were not expected: audit list\nRun with --help for more information."
    static let appsRefusal = "The following arguments were not expected: apps\nRun with --help for more information."

    static func devicesRunner(devices: String, apps: String, pending: String = pendingWaiting) -> PreviewRunner {
        PreviewRunner(
            reads: reads(status: running, service: serviceRunning, settings: defaults).merging(
                [ServerVerbs.devices: devices, ServerVerbs.apps: apps, ServerVerbs.pair: pairOffer, ServerVerbs.pending: pending],
                uniquingKeysWith: { $1 }))
    }

    /// People's world (10c): the list and the month's use, a member's page's
    /// reads -- their devices and apps, the stored keys, bob's standing
    /// answers, the permissions, the task limits -- and the add sheet's dry run.
    static func peopleRunner(
        list: String, usage: String, bob: String = usageBob, tasks: Bool = true,
        completions: [String: String]? = nil
    ) -> PreviewRunner {
        var documents = reads(status: running, service: serviceRunning, settings: defaults)
        documents[PeopleVerbs.list] = list
        documents[PeopleVerbs.usage] = usage
        documents[PeopleVerbs.usage("bob", period: .month)] = bob
        documents[PeopleVerbs.usage("carol", period: .month)] = usageCarol
        documents[PeopleVerbs.usage("erin", period: .month)] = usageErin
        documents[PeopleVerbs.usage("dave", period: .month)] = usageErin
        documents[ServerVerbs.devices] = devicesPeople
        documents[ServerVerbs.apps] = appsBeyond
        documents[PeopleVerbs.keys] = authList
        documents[PeopleVerbs.personGrants("bob")] = grantsBob
        for name in ["carol", "dave", "erin"] { documents[PeopleVerbs.personGrants(name)] = grantsNone }
        documents[PeopleVerbs.permissions] = permissions
        documents[PeopleVerbs.add("bob", preset: "family", dryRun: true)] = addFamilyDryRun
        documents[PeopleVerbs.access("dave", AccessChange(allow: ["tools:edit"]), dryRun: true)] = accessDryRun
        documents[ServerVerbs.activity] = activityIdle
        var commands: [[String]: String] = [:]
        if tasks {
            for (key, value) in [(TaskLimitKey.ownerSlots, "1"), (.memberSlots, "2"), (.perMember, "1"), (.queuePerMember, "10")] {
                commands[PeopleVerbs.taskLimit(key)] = value + "\n"
            }
        }
        let refused: [[String]: (Int32, String)] = [
            PeopleVerbs.access("bob", AccessChange(allow: ["backend:household"]), dryRun: true): (1, refusedMetered)
        ]
        if let completions {
            return PreviewRunner(reads: documents, refused: refused, completions: completions, commands: commands)
        }
        return PreviewRunner(reads: documents, refused: refused, commands: commands)
    }

    /// The add sheet, bob on Family said before it is written.
    static func addPerson() -> AddPersonViewModel {
        let model = window(.people)
        model.openAddPerson()
        let sheet = model.addPerson!
        sheet.name = "bob"
        Task { await sheet.previewAdd() }
        return sheet
    }

    /// The access editor: bob given a metered backend -- refused in the
    /// CLI's words -- or dave given editing, said before it applies.
    static func access(refused: Bool) -> AccessEditorViewModel {
        let model = window(.people)
        let editor = AccessEditorViewModel(window: model, person: refused ? "bob" : "dave")
        keep.append(model)
        Task {
            await model.people.readList()
            if refused { editor.add(.backends, "household") } else { editor.toggle(.tools, "edit") }
            await editor.previewChange()
        }
        return editor
    }

    /// The household key's sheet for bob, his grant and limit as listed.
    static func grant() -> KeyGrantViewModel {
        let model = window(.people)
        let sheet = KeyGrantViewModel(window: model, person: "bob")
        keep.append(model)
        Task {
            await model.people.read()
            await sheet.opened()
        }
        return sheet
    }

    /// The pairing sheet in `state`, over the recorded offer -- its code and
    /// secret the placeholder -- at two minutes past its minting.
    static func pairing(_ state: Pairing) -> PairingViewModel {
        let runner: PreviewRunner =
            switch state {
            case .waiting: devicesRunner(devices: devicesList, apps: appsList)
            case .paired: devicesRunner(devices: devicesList, apps: appsList, pending: pendingRedeemed)
            case .older: PreviewRunner(refused: [ServerVerbs.pair: (109, devicesRefusal)])
            }
        let window = ServerWindowViewModel(
            runner: runner, remembered: "devices", interval: .seconds(3600),
            pairingInterval: state == .paired ? .milliseconds(10) : .seconds(3600), now: { now })
        window.locate = { LocalBinary(url: previewBinary, versionLine: "apogee 0.2.4 (release)", identity: "preview") }
        let sheet = PairingViewModel(window: window)
        Task { await sheet.start() }
        // The sheet holds its window weakly: the preview keeps it.
        keep.append(window)
        return sheet
    }

    /// The scope editor over an app asking for more than it has.
    static func scope() -> ScopeEditorViewModel {
        let model = window(.apps)
        model.openScope("Shortcuts")
        return model.scopeEditor!
    }

    /// The windows a sheet's preview keeps alive.
    static var keep: [ServerWindowViewModel] = []

    /// The window in `world`, opened -- its reads made from the documents,
    /// its poll too slow to run while the preview shows.
    static func window(_ world: World) -> ServerWindowViewModel {
        let runner = runner(world)
        let model = ServerWindowViewModel(runner: runner, remembered: world.place, interval: .seconds(3600), now: { now })
        model.locate = { LocalBinary(url: previewBinary, versionLine: "apogee 0.2.4 (release)", identity: "preview") }
        Task {
            await model.refreshOffer()
            await model.opened()
            if world == .auditDevices { await model.audit.choose(who: .device) }
            switch world {
            case .member(let name): await model.people.open(name)
            case .memberAtLimit, .memberOlderParts: await model.people.open("bob")
            default: break
            }
            if world == .gone {
                runner.reads.withLock { $0 = reads(status: none, service: serviceAbsent, settings: defaults) }
                await model.refreshOffer()
            }
        }
        return model
    }
}
#endif
