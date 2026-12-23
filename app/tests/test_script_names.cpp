// A running job's source is matched back to the stored file it came from.
#include "../src/service/script_names.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

int main() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "p4_script_names_test";
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::ofstream(dir / "cosmouse.js") << "// cosmouse\r\nvar step = Math.PI / 90.0;\r\nmove(1,1);\r\n\r\n";
    std::ofstream(dir / "hello.js") << "type(\"hi\")\n";
    std::ofstream(dir / "notes.txt") << "type(\"hi\")\n";

    using service::script_name_for_source;
    expect(script_name_for_source("// cosmouse\nvar step = Math.PI / 90.0;\nmove(1,1);", dir.string()) ==
               "cosmouse.js",
           "CRLF and trailing blank lines do not stop a match");
    expect(script_name_for_source("type(\"hi\")\n", dir.string()) == "hello.js",
           "only .js files are candidates");
    expect(script_name_for_source("type(\"other\")", dir.string()).empty(),
           "an inline script matches nothing");
    expect(script_name_for_source("", dir.string()).empty(), "empty source matches nothing");
    expect(script_name_for_source("x", (dir / "missing").string()).empty(), "a missing dir is not an error");

    using service::read_stored_script;
    expect(read_stored_script("hello.js", dir.string()) == "type(\"hi\")\n",
           "a stored payload is read by its bare name");
    expect(read_stored_script("nope.js", dir.string()).empty(),
           "a name that is not there reads nothing");
    expect(read_stored_script("", dir.string()).empty(), "an empty name reads nothing");
    expect(read_stored_script("..", dir.string()).empty(), "'..' reads nothing");
    expect(read_stored_script("../hello.js", dir.string()).empty(),
           "a path separator is refused, not followed out of the dir");
    expect(read_stored_script(std::string("a\x01" "b.js"), dir.string()).empty(),
           "a control byte in the name is refused");
    expect(read_stored_script("hello.js", dir.string(), 3).empty(),
           "a file larger than the cap reads nothing, not a truncated script");

    using service::filter_names;
    const std::vector<std::string> names = {
        "hello.js", "win_recon.js", "linux_enum.js", "mac_prompt.js", "exfil_wifi.js"};
    expect(filter_names(names, "").size() == names.size(), "an empty query matches every name");
    expect(filter_names(names, "   ").size() == names.size(),
           "a whitespace-only query matches every name");
    expect(filter_names(names, ".js").size() == names.size(),
           "a substring in every name matches all of them");
    expect(filter_names(names, "zzz").empty(), "a query that matches nothing returns nothing");
    {
        const auto hits = filter_names(names, "win");
        expect(hits.size() == 1 && hits[0] == 1, "'win' matches win_recon.js only");
    }
    {
        const auto hits = filter_names(names, "ENUM");
        expect(hits.size() == 1 && hits[0] == 2, "the match is case-insensitive");
    }
    {
        const auto hits = filter_names(names, "i");  // win_recon, linux_enum, exfil_wifi
        expect(hits.size() == 3 && hits[0] == 1 && hits[1] == 2 && hits[2] == 4,
               "matches come back as original indices, in order");
    }

    fs::remove_all(dir);
    std::printf("\n%s\n", failures ? "SCRIPT NAME FAILURES" : "ALL SCRIPT NAME CHECKS PASS");
    return failures ? 1 : 0;
}
