#pragma once

#include <string>

namespace service {

// Which stored payload is a running job executing?
//
// The engine reports a job's source text, never the file it came from, so a
// job started from a file is matched back to that file by content. Empty when
// nothing in `dir` matches (a script sent inline, or a file edited since).
std::string script_name_for_source(const std::string& source, const std::string& dir);

} // namespace service
