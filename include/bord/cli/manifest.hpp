/// @file manifest.hpp
/// @brief Describing an existing command-line program in bord.json, so bordwerk can drive it without code changes.
///
/// Format (UTF-8 JSON; unknown keys are ignored, so manifests can carry comments as "_comment"):
/// ```json
/// {
///   "name": "Sweeper", "tagline": "Free disk space", "program": "sweeper",
///   "commands": [
///     {"name": "scan", "title": "Scan", "summary": "Find what fills the disks", "group": "Clean", "icon": "⌕",
///      "confirm": false, "args": ["scan"],
///      "params": [{"name": "root", "title": "Folder", "kind": "path", "default": "/", "required": true,
///                  "help": "Where to start"},
///                 {"name": "depth", "title": "Depth", "kind": "integer", "default": "3", "min": 1, "max": 64},
///                 {"name": "mode", "kind": "choice", "choices": ["fast", "full"]},
///                 {"name": "dry-run", "kind": "flag", "default": "true"}]}
///   ],
///   "metrics": [
///     {"name": "disk.free", "title": "Free space", "unit": "GiB", "kind": "gauge", "min": 0, "max": 500,
///      "warn_at": 20, "bad_at": 5, "lower_is_worse": true, "period_ms": 5000,
///      "args": ["df", "--json"], "parse": "json:free_gib"}
///   ],
///   "file_actions": [
///     {"name": "clean", "title": "Clean this folder", "applies": "directories", "multiple": false, "confirm": true,
///      "args": ["clean", "--path"]},
///     {"name": "view", "title": "View", "applies": "files", "multiple": false, "confirm": false, "opens": true,
///      "args": ["view"]}
///   ],
///   "milestones": [
///     {"name": "first-scan", "title": "First look", "description": "Run a scan", "badge": "★",
///      "kind": "command_runs", "target": "scan", "threshold": 1}
///   ]
/// }
/// ```
/// - A command runs `program args... <invocation.to_arguments()>`; its output lines go to Output::line; exit code 0
///   is kOk, another code kSystemError after a line "exit status N".
/// - "min" and "max" of a parameter may be given alone; those of kind "number" may be fractions. A flag without a
///   "default" is off; an integer and a number need one.
/// - A metric runs `program args...` (timeout: its period) and parses the output, without what goes to stderr: "number"
///   (default) the first decimal number in it; "json:<key>" the number (or string, for kind "text") at <key> of a JSON
///   object (dots in <key> go into nested objects); "text" the first line, trimmed.
/// - A file action runs `program args... <paths...>`.
/// - kind values: params "flag", "integer", "number", "text", "path", "choice"; metrics "gauge", "counter",
///   "value", "text"; applies "files", "directories", "both"; milestones "command_runs", "metric_at_least",
///   "metric_at_most". "icon" and "badge" are one glyph.

#ifndef BORD_CLI_MANIFEST_HPP
#define BORD_CLI_MANIFEST_HPP

#include <memory>
#include <string>
#include <string_view>

#include "bord/host/registry.hpp"
#include "takt/core/status.hpp"

namespace bord::cli {

/// Parses manifest text @p json into a new Registry whose run and sample functions run the program.
/// @param[out] error on failure, a sentence naming what is wrong and where (e.g. "commands[2].params[0]: unknown
/// kind \"bool\"").
/// @return kOk; kInvalidArgument for malformed JSON, a missing name/program, an unknown kind, or a registration
/// the Registry refuses (its status otherwise: kAlreadyExists for duplicate names).
[[nodiscard]] takt::Status parse_manifest(std::string_view json, std::unique_ptr<host::Registry>& out,
                                          std::string& error) noexcept;

/// Reads the file @p path (at most 1 MiB) and parses it. kNotFound and the file errors as taktwerk returns them.
[[nodiscard]] takt::Status load_manifest(const std::string& path, std::unique_ptr<host::Registry>& out,
                                         std::string& error) noexcept;

/// The first decimal number in @p text ("Free: 12.5 GiB" -> 12.5; optional sign, optional fraction).
/// @return false when there is none.
[[nodiscard]] bool first_number(std::string_view text, double& out) noexcept;

}  // namespace bord::cli

#endif  // BORD_CLI_MANIFEST_HPP
