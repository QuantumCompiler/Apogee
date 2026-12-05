#include "operations/graph_sources.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include "agentloop/attachments.h"
#include "embedstore/store.h"
#include "platform/file_lock.h"
#include "support/env_guard.h"

/// The bridge from a walk to a source build (27k, 27n): the files a walk
/// found as a build takes them, the one disk reader, and the test a chat's
/// folder attachment takes before its code graph is built -- whether
/// anything in it is a language a vendored grammar parses, outside a vendored
/// directory.
namespace {

using apogee::commands::offers_code;
using apogee::commands::source_files_under;
using apogee::commands::source_member;

}  // namespace

TEST_CASE("a folder offers code when a vendored grammar claims a file outside a vendored directory",
          "[operations][graph][attachments]") {
    struct Row {
        std::vector<std::string> files;
        bool code;
    };

    const std::vector<Row> rows{
        {.files = {}, .code = false},
        {.files = {"README.md", "notes.txt", "data.json", "Makefile", "build.cmake"},
         .code = false},
        {.files = {"main.py"}, .code = true},
        {.files = {"docs/guide.md", "src/lib.rs"}, .code = true},
        // A header alone is code: C, or C++ when the tree holds C++.
        {.files = {"include/api.h"}, .code = true},
        // An extension is read whatever its case.
        {.files = {"tools/RUN.SH"}, .code = true},
        {.files = {"script.lua", "style.css", "page.html"}, .code = false},
        // Vendored or built, wherever it sits: someone else's code.
        {.files = {"third_party/zlib/inflate.c", "README.md"}, .code = false},
        {.files = {"web/node_modules/left-pad/index.js"}, .code = false},
        {.files = {"vendor/github.com/x/y.go", "cmake-build-debug/gen.cpp"}, .code = false},
        {.files = {"third_party/dep.py", "app/main.go"}, .code = true},
        // A name that only looks vendored is the tree's own.
        {.files = {"vendored/tool.py"}, .code = true},
        {.files = {"every/language/Program.cs"}, .code = true},
        {.files = {"web/App.tsx", "web/index.ts", "web/legacy.js"}, .code = true},
        {.files = {"pkg/Main.java", "lib/thing.rb"}, .code = true},
    };
    for (const Row& row : rows) {
        INFO(row.files.size() << " files, first: " << (row.files.empty() ? "" : row.files[0]));
        CHECK(offers_code(row.files) == row.code);
    }
}

TEST_CASE("a walk's files become a build's: relative to the folder, a file outside it left out",
          "[operations][graph][attachments]") {
    const std::filesystem::path root{"/work/repo/src"};
    const std::vector<apogee::agentloop::FoundFile> found{
        {.path = "/work/repo/src/main.py", .name = "src/main.py", .bytes = 10},
        {.path = "/work/repo/src/pkg/util.py", .name = "src/pkg/util.py", .bytes = 10},
        {.path = "/work/repo/other/x.py", .name = "other/x.py", .bytes = 10},
        {.path = "/work/repo/src/./pkg/../doc.md", .name = "src/doc.md", .bytes = 10},
    };
    const std::vector<std::string> expected{"main.py", "pkg/util.py", "doc.md"};
    CHECK(source_files_under(found, root) == expected);
    // `/work/repo/src/` is the same folder.
    CHECK(source_files_under(found, "/work/repo/src/") == expected);
    // A folder's walk, as the attach and `graph build --source` both make it.
    const apogee::testing::TempDir dir{"graph-sources-" + std::to_string(std::random_device{}())};
    const std::filesystem::path tree = dir.path() / "tree";
    std::filesystem::create_directories(tree / "pkg");
    std::ofstream{tree / "a.py"} << "x = 1\n";
    std::ofstream{tree / "pkg" / "b.py"} << "y = 2\n";
    const apogee::agentloop::FoundFiles walked =
        apogee::agentloop::find_attachment_files("tree", dir.path());
    CHECK(source_files_under(walked.files, tree) == std::vector<std::string>{"a.py", "pkg/b.py"});
    CHECK(source_files_under(apogee::agentloop::find_attachment_files(".", tree).files, tree) ==
          std::vector<std::string>{"a.py", "pkg/b.py"});
}

TEST_CASE("a source member reads its files from its root, byte for byte, or says why not",
          "[operations][graph][attachments]") {
    const apogee::testing::TempDir dir{"graph-member-" + std::to_string(std::random_device{}())};
    std::filesystem::create_directories(dir.path() / "pkg");
    const std::string bytes = std::string{"def f():\r\n    return '\xc3\xa9'\n"} + '\0' + "tail";
    std::ofstream{dir.path() / "pkg" / "a.py", std::ios::binary} << bytes;
    const apogee::graph::SourceMember member =
        source_member("tree", dir.path(), {"pkg/a.py", "gone.py"});
    CHECK(member.label == "tree");
    CHECK(member.files == std::vector<std::string>{"pkg/a.py", "gone.py"});
    std::string error;
    CHECK(member.read("pkg/a.py", error) == std::optional<std::string>{bytes});
    CHECK_FALSE(member.read("gone.py", error).has_value());
    CHECK(error == "cannot open");
}

TEST_CASE("the graph build lock: a build holds it, a delete is refused at once while it does",
          "[operations][graph][lock][57t]") {
    using apogee::commands::delete_named_graph;
    using apogee::commands::graph_build_lock_path;
    using apogee::commands::lock_graph_build;
    using apogee::commands::NamedGraphDeletion;
    const apogee::testing::TempDir dir{"graph-lock-" + std::to_string(std::random_device{}())};
    const std::filesystem::path db = dir.path() / "graphs" / "work.db";
    CHECK(graph_build_lock_path(db) == dir.path() / "graphs" / "work.db.build.lock");

    // Nothing to delete: absent, and no lock taken for it.
    CHECK(delete_named_graph(db, "work").outcome == NamedGraphDeletion::Outcome::Absent);

    std::string refusal;
    std::optional<apogee::platform::FileLock> build = lock_graph_build(db, "work", refusal);
    REQUIRE(build.has_value());  // its folder made for it
    {
        apogee::embedstore::Store store{db};
        (void)store.upsert_node("Atlas", "system", "");
    }
    // A second build waits, briefly, then refuses in words every surface says.
    const auto started = std::chrono::steady_clock::now();
    CHECK_FALSE(lock_graph_build(db, "work", refusal, std::chrono::milliseconds{50}).has_value());
    CHECK(std::chrono::steady_clock::now() - started >= std::chrono::milliseconds{50});
    CHECK(refusal ==
          "another build or a delete of \"work\" is running -- wait for it to finish, then build "
          "again");
    // A delete is refused at once, naming the build, and touches nothing.
    const NamedGraphDeletion refused = delete_named_graph(db, "work");
    CHECK(refused.outcome == NamedGraphDeletion::Outcome::Building);
    CHECK(refused.message ==
          "a build of \"work\" is running -- stop it, or wait for it, then delete");
    CHECK(std::filesystem::exists(db));

    // The build ends (or dies -- the system lets go either way): the delete
    // goes through, counting what went.
    build->release();
    const NamedGraphDeletion deleted = delete_named_graph(db, "work");
    CHECK(deleted.outcome == NamedGraphDeletion::Outcome::Deleted);
    CHECK(deleted.stats.nodes == 1);
    CHECK_FALSE(std::filesystem::exists(db));
    CHECK_FALSE(std::filesystem::exists(db.string() + "-wal"));
    // The next build takes the lock as if nothing had happened.
    CHECK(lock_graph_build(db, "work", refusal).has_value());
}

TEST_CASE("a listed tree is found however it is spelled: by its normal form, then by the folder",
          "[operations][graph][sources][M66]") {
    // CLI-M66: `graph build <graph> --source <dir>` compared the folder's
    // normal form with the config's text byte for byte, so a tree written by
    // hand in another spelling was added twice and refused as two trees of
    // one name. The match reads the normal form every writer records, then
    // the folder itself where both paths exist.
    using apogee::commands::absolute_source_path;
    using apogee::commands::listed_source_tree;
    const apogee::testing::TempDir dir{"graph-listed-" + std::to_string(std::random_device{}())};
    const std::filesystem::path parent = dir.path() / "home";
    const std::filesystem::path project = parent / "project";
    std::filesystem::create_directories(project);
    std::filesystem::create_directories(parent / "x");
    const std::string absolute = absolute_source_path(project.string());
    const std::string native = project.string();
    const std::string sep{std::filesystem::path::preferred_separator};

    // The CLI's own spelling, and each a person writes by hand.
    for (const std::string& spelled :
         {absolute, native, native + sep, native + sep + ".",
          parent.string() + sep + "." + sep + "project",
          parent.string() + sep + "x" + sep + ".." + sep + "project"}) {
        INFO(spelled);
        CHECK(listed_source_tree({"/elsewhere/other", spelled}, absolute) ==
              std::optional<std::size_t>{1});
    }
#ifdef _WIN32
    // Windows' natural spelling: backslashes, as a JSONC config writes them.
    std::string backslashed = absolute;
    std::ranges::replace(backslashed, '/', '\\');
    CHECK(listed_source_tree({backslashed}, absolute) == std::optional<std::size_t>{0});
#endif

    CHECK(listed_source_tree({}, absolute) == std::nullopt);

    // A link to the folder is the folder (where the system lets a test make one).
    const std::filesystem::path link = dir.path() / "link";
    std::error_code code;
    std::filesystem::create_directory_symlink(project, link, code);
    if (!code) {
        CHECK(listed_source_tree({link.string()}, absolute) == std::optional<std::size_t>{0});
        // The normal form first: the tree as listed wins over an earlier link.
        CHECK(listed_source_tree({link.string(), native}, absolute) ==
              std::optional<std::size_t>{1});
    } else {
        WARN("no directory symlink here: " << code.message());
    }

    // Another case names the folder only where the filesystem folds case
    // (macOS's default APFS, NTFS): found by the folder itself.
    const std::filesystem::path shouted = parent / "PROJECT";
    if (std::filesystem::exists(shouted, code)) {
        CHECK(listed_source_tree({shouted.string()}, absolute) == std::optional<std::size_t>{0});
    } else {
        CHECK(listed_source_tree({shouted.string()}, absolute) == std::nullopt);
    }

    // Another folder of the same name is another tree.
    const std::filesystem::path other = dir.path() / "else" / "project";
    std::filesystem::create_directories(other);
    CHECK(listed_source_tree({other.string()}, absolute) == std::nullopt);
    // A tree that is gone matches by its spelling alone: the normal form
    // still finds it, and another case of it is not asked of the disk.
    const std::filesystem::path gone = parent / "gone";
    const std::string gone_absolute = absolute_source_path(gone.string());
    CHECK(listed_source_tree({gone.string() + sep}, gone_absolute) ==
          std::optional<std::size_t>{0});
    CHECK(listed_source_tree({(parent / "GONE").string()}, gone_absolute) == std::nullopt);
}
