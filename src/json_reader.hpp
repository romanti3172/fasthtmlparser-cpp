// The JSON reader of the library (json.cpp), for the JSON-LD reader.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "fasthtmlparser/json.hpp"

namespace fasthtmlparser::detail {

/// Reads the values of text one after another, as System.Text.Json's Utf8JsonReader reads them with trailing commas
/// allowed, comments skipped, a depth of 64 at most and several values at the top ("{...}{...}", "{...} {...}").
/// False at the first mistake, with what is wrong in error; the values read before it are in values. Text that is not
/// UTF-8 is read as .NET reads it (each broken sequence as U+FFFD).
bool read_json_values(std::string_view text, std::vector<JsonValue>& values, std::string& error);

} // namespace fasthtmlparser::detail
