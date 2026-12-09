import Foundation

/// Which folders this Mac may offer a server (GUI 7b), as the CLI's device
/// door judges its own grant (60b's `grant_refusal`): never the file system's
/// root, never the home folder, never a folder that holds an Apogee home or
/// lies inside one -- where its secrets are. A folder is judged by where it
/// leads, its links followed, by whole path components.
public enum GrantRule {
    /// Why `folder` can never be granted, in one line; `nil` when it can be.
    /// `apogeeHomes` are this Mac's (`~/.apogee`, `~/.apogee-dev`), whether
    /// or not they exist yet.
    public static func refusal(folder: URL, home: URL, apogeeHomes: [URL]) -> String? {
        let shown = folder.path
        let path = components(folder)
        if path.isEmpty { return "\(shown) is the file system's root: grant a project folder" }
        if path.contains(where: { $0.contains("\n") }) { return "\(shown) has a line break in its name: grant a project folder" }
        if path == components(home) { return "\(shown) is the home folder: grant a project folder" }
        for apogee in apogeeHomes {
            let root = components(apogee)
            if path.starts(with: root) || root.starts(with: path) {
                return "\(shown) holds or is inside an Apogee home (\(apogee.path)), where its secrets are: grant a project folder"
            }
        }
        return nil
    }

    /// The folder's path, its links followed and `.`/`..` resolved, as its
    /// components below `/`.
    static func components(_ url: URL) -> [String] {
        url.standardizedFileURL.resolvingSymlinksInPath().pathComponents.filter { $0 != "/" }
    }
}
