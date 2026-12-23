#include "script_names.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <system_error>

namespace service {
namespace {

// Line endings and trailing blank space differ between how a file is stored
// and how the engine echoes it back; neither changes what the script does.
std::string normalised(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c != '\r') {
            out.push_back(c);
        }
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ' || out.back() == '\t')) {
        out.pop_back();
    }
    return out;
}

} // namespace

std::string script_name_for_source(const std::string& source, const std::string& dir) {
    const std::string want = normalised(source);
    if (want.empty()) {
        return {};
    }
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".js") {
            continue;
        }
        std::ifstream in(entry.path(), std::ios::binary);
        std::ostringstream body;
        body << in.rdbuf();
        if (normalised(body.str()) == want) {
            return entry.path().filename().string();
        }
    }
    return {};
}

std::string read_stored_script(const std::string& bare_name, const std::string& dir,
                               std::size_t max_bytes) {
    if (bare_name.empty() || bare_name == "." || bare_name == "..") {
        return {};
    }
    for (char c : bare_name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (c == '/' || c == '\\' || u < 0x20) {
            return {};  // not a plain file name: refuse rather than walk out of dir
        }
    }
    std::error_code ec;
    const std::filesystem::path path = std::filesystem::path(dir) / bare_name;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > max_bytes) {
        return {};  // missing, unreadable, or too large to be a keystroke script
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream body;
    body << in.rdbuf();
    return body.str();
}

namespace {
std::string to_lower(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}
}  // namespace

std::vector<int> filter_names(const std::vector<std::string>& names, const std::string& query) {
    std::string needle = to_lower(query);
    while (!needle.empty() && needle.front() == ' ') {
        needle.erase(needle.begin());
    }
    while (!needle.empty() && needle.back() == ' ') {
        needle.pop_back();
    }

    std::vector<int> out;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (needle.empty() || to_lower(names[i]).find(needle) != std::string::npos) {
            out.push_back(static_cast<int>(i));
        }
    }
    return out;
}

} // namespace service
