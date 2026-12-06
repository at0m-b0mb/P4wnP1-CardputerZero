/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "application_config.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <utility>
#include <vector>

namespace app {
namespace {

std::string trim(std::string value) {
    const auto is_not_space = [](unsigned char character) {
        return !std::isspace(character);
    };

    value.erase(value.begin(), std::find_if(value.begin(), value.end(), is_not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), is_not_space).base(), value.end());
    return value;
}

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

bool parse_bool(const std::string& value, bool& result) {
    const auto normalized = lowercase(trim(value));
    if (normalized == "yes" || normalized == "true" || normalized == "1") {
        result = true;
        return true;
    }
    if (normalized == "no" || normalized == "false" || normalized == "0") {
        result = false;
        return true;
    }
    return false;
}

bool is_section(const std::string& line, const std::string& expected) {
    const auto normalized = trim(line);
    return normalized.size() >= 2 && normalized.front() == '[' && normalized.back() == ']' &&
           lowercase(trim(normalized.substr(1, normalized.size() - 2))) == expected;
}

bool is_key(const std::string& line, const std::string& expected) {
    const auto separator = line.find('=');
    return separator != std::string::npos &&
           lowercase(trim(line.substr(0, separator))) == expected;
}

} // namespace

bool load_application_config(const std::string& path,
                             ApplicationConfig& config,
                             std::string& error) {
    error.clear();
    std::ifstream input(path);
    if (!input) {
        error = "could not open file";
        return false;
    }

    std::string section;
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        line = trim(line);
        if (line.empty() || line.front() == '#' || line.front() == ';') {
            continue;
        }

        if (line.front() == '[' && line.back() == ']') {
            section = lowercase(trim(line.substr(1, line.size() - 2)));
            continue;
        }

        const auto separator = line.find('=');
        if (separator == std::string::npos) {
            continue;
        }

        // A value we cannot read is SKIPPED, keeping that key's default, and
        // the rest of the file is still read. Stopping at it (as this did)
        // left every later key at its default, and the next save wrote those
        // defaults back: "dark_mode=on" above setup_shown=yes brought the
        // first-run walkthrough back and lost network_mode. `error` names
        // the skipped line for the log; the load itself still succeeds.
        const auto key = lowercase(trim(line.substr(0, separator)));
        if (section == "application" && key == "dark_mode") {
            if (!parse_bool(line.substr(separator + 1), config.dark_mode)) {
                error = "ignored invalid dark_mode value at line " + std::to_string(line_number);
            }
        }
        else if (section == "application" && key == "setup_shown") {
            if (!parse_bool(line.substr(separator + 1), config.setup_shown)) {
                error = "ignored invalid setup_shown value at line " + std::to_string(line_number);
            }
        }
        else if (section == "application" && key == "network_mode") {
            // A closed set. Anything else loads as the safe default rather than
            // failing the whole config, so a newer build's value (or a typo)
            // never leaves the panel unable to start.
            const auto value = lowercase(trim(line.substr(separator + 1)));
            config.network_mode = (value == "share") ? "share" : "normal";
        }
    }

    return true;
}

bool save_application_config(const std::string& path,
                             const ApplicationConfig& config,
                             std::string& error) {
    error.clear();

    const std::filesystem::path config_path(path);
    const auto parent = config_path.parent_path();
    if (!parent.empty()) {
        std::error_code filesystem_error;
        std::filesystem::create_directories(parent, filesystem_error);
        if (filesystem_error) {
            error = "could not create parent directory: " + filesystem_error.message();
            return false;
        }
    }

    std::vector<std::string> lines;
    std::ifstream input(path);
    std::string line;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }

    // Every key this function owns in the [application] section, in a stable
    // order. Existing lines for these keys are replaced in place; any that the
    // file does not already carry are appended to the section. Lines for other
    // keys, comments and blank lines are preserved untouched, so a config a
    // human edited by hand keeps its shape.
    const std::vector<std::pair<std::string, std::string>> managed = {
        {"dark_mode", config.dark_mode ? "yes" : "no"},
        {"setup_shown", config.setup_shown ? "yes" : "no"},
        {"network_mode", config.network_mode},
    };
    std::vector<bool> written(managed.size(), false);

    const auto managed_index = [&](const std::string& current_line) -> int {
        for (std::size_t i = 0; i < managed.size(); ++i) {
            if (is_key(current_line, managed[i].first)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    const auto append_unwritten = [&](std::vector<std::string>& out) {
        for (std::size_t i = 0; i < managed.size(); ++i) {
            if (!written[i]) {
                out.push_back(managed[i].first + "=" + managed[i].second);
                written[i] = true;
            }
        }
    };

    std::vector<std::string> updated;
    bool in_application_section = false;
    bool found_application_section = false;

    for (const auto& current_line : lines) {
        const auto normalized = trim(current_line);
        const bool section_header = normalized.size() >= 2 && normalized.front() == '[' &&
                                    normalized.back() == ']';
        if (section_header) {
            // Leaving the application section: flush any keys it did not carry
            // so they land inside the section rather than after a later one.
            if (in_application_section) {
                append_unwritten(updated);
            }
            in_application_section = is_section(current_line, "application");
            found_application_section = found_application_section || in_application_section;
        }

        if (in_application_section) {
            const int idx = managed_index(current_line);
            if (idx >= 0) {
                if (!written[idx]) {
                    updated.push_back(managed[idx].first + "=" + managed[idx].second);
                    written[idx] = true;
                }
                continue;  // drop the old line (and any duplicates)
            }
        }
        updated.push_back(current_line);
    }

    // The application section was the last one in the file (or the only one):
    // its missing keys are appended at the end.
    if (in_application_section) {
        append_unwritten(updated);
    }

    const bool all_written = std::all_of(written.begin(), written.end(),
                                         [](bool value) { return value; });
    if (!all_written) {
        if (!updated.empty() && !updated.back().empty()) {
            updated.emplace_back();
        }
        if (!found_application_section) {
            updated.emplace_back("[application]");
        }
        append_unwritten(updated);
    }

    // Written beside the real file, flushed to disk, then renamed over it.
    // Truncating in place meant a power cut mid-write -- this is a handheld
    // that gets unplugged -- left an empty config, and with it the first-run
    // walkthrough and its one-time password handling all over again.
    std::string text;
    for (const auto& updated_line : updated) {
        text += updated_line;
        text += '\n';
    }
    const std::string temp_path = path + ".tmp";
    const int fd = ::open(temp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        error = "could not open file for writing";
        return false;
    }
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            ::close(fd);
            ::unlink(temp_path.c_str());
            error = "failed while writing file";
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    if (::fsync(fd) != 0 || ::close(fd) != 0) {
        ::unlink(temp_path.c_str());
        error = "failed while writing file";
        return false;
    }
    if (::rename(temp_path.c_str(), path.c_str()) != 0) {
        ::unlink(temp_path.c_str());
        error = "could not replace the config file";
        return false;
    }
    // Best effort: make the rename itself durable.
    const std::string dir = parent.empty() ? std::string(".") : parent.string();
    if (const int dfd = ::open(dir.c_str(), O_RDONLY | O_CLOEXEC); dfd >= 0) {
        ::fsync(dfd);
        ::close(dfd);
    }

    return true;
}

} // namespace app
