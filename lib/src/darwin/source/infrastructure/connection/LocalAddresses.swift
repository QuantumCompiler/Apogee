import Darwin
import Foundation

/// This Mac's own addresses and names (GUI 7a): what a server address is
/// held against at pairing, so the app never connects to a server on its own
/// machine -- a Mac with Apogee installed keeps its pipes.
public enum LocalAddresses {
    /// Every address of this Mac's interfaces, IPv4 and IPv6, as text
    /// (`192.168.1.20`, `fe80::1`), loopback included.
    public static func interfaceAddresses() -> Set<String> {
        var found: Set<String> = []
        var list: UnsafeMutablePointer<ifaddrs>?
        guard getifaddrs(&list) == 0, let first = list else { return found }
        defer { freeifaddrs(list) }
        var cursor: UnsafeMutablePointer<ifaddrs>? = first
        while let entry = cursor {
            if let address = entry.pointee.ifa_addr {
                let family = Int32(address.pointee.sa_family)
                if family == AF_INET || family == AF_INET6 {
                    var host = [CChar](repeating: 0, count: Int(NI_MAXHOST))
                    let length = socklen_t(family == AF_INET ? MemoryLayout<sockaddr_in>.size : MemoryLayout<sockaddr_in6>.size)
                    if getnameinfo(address, length, &host, socklen_t(host.count), nil, 0, NI_NUMERICHOST) == 0 {
                        let text = String(decoding: host.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
                        found.insert(String(text.split(separator: "%").first ?? Substring(text)).lowercased())
                    }
                }
            }
            cursor = entry.pointee.ifa_next
        }
        return found
    }

    /// This Mac's host names: its own, and its `.local` name.
    public static func hostNames() -> Set<String> {
        var names: Set<String> = ["localhost"]
        let host = ProcessInfo.processInfo.hostName.lowercased()
        if !host.isEmpty {
            names.insert(host)
            if let short = host.split(separator: ".").first {
                names.insert(String(short))
                names.insert(String(short) + ".local")
            }
        }
        return names
    }
}
