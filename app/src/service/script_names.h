#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace service {

// Which stored payload is a running job executing?
//
// The engine reports a job's source text, never the file it came from, so a
// job started from a file is matched back to that file by content. Empty when
// nothing in `dir` matches (a script sent inline, or a file edited since).
std::string script_name_for_source(const std::string& source, const std::string& dir);

// Read a stored payload by its bare name (e.g. "recon.js") from `dir`, so the
// Inspector can read a script WITHOUT running it -- the engine has no RPC for a
// stored script's source, only a running job's.
//
// Defensive on purpose: a name that is not a plain file name -- empty, or with
// a path separator or a control byte -- reads nothing, so a hostile listing
// cannot walk out of `dir`. A file larger than `max_bytes` also reads nothing:
// a keystroke script is tiny, and this bounds the Inspector's work the same way
// the reply parsers are bounded (catalog.h). Empty return means "could not read
// it", which the screen words as such rather than as an empty script.
std::string read_stored_script(const std::string& bare_name, const std::string& dir,
                               std::size_t max_bytes = 512 * 1024);

// Indices into `names` whose value contains `query`, matched case-insensitively
// and in their original order, for the Payloads library filter. A query that is
// empty or only spaces matches every name, so the filter starts wide and
// narrows as the operator types. Pure, so the matching is pinned on a host.
std::vector<int> filter_names(const std::vector<std::string>& names, const std::string& query);

} // namespace service
