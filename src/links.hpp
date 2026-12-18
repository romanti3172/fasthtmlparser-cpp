// Links: href / src made absolute against the page URL, written as .NET's System.Uri writes them.
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace fasthtmlparser::detail {

/// A parsed URL; every field is a byte string (the UTF-8 bytes), as Go's net/url keeps them.
struct Url {
    std::string scheme;
    std::string opaque;
    std::optional<std::string> user; // the userinfo as written back (escaped)
    std::string host;
    std::string path;     // decoded
    std::string raw_path; // the path as written, when it differs from the default escaping of path
    bool force_query = false;
    std::string raw_query;
    bool force_fragment = false; // a '#' with nothing after it: .NET keeps it ("#" gives "page#")
    std::string fragment; // decoded
    std::string raw_fragment;
};

/// Parses a page URL with its own scheme and host; none for anything else.
std::optional<Url> absolute_url(std::string_view s);

/// A link with a scheme of its own ("https://...", "mailto:...", "file:..."), as .NET's Uri reads it absolute.
bool is_absolute_link(std::string_view link);

/// The raw attribute value with its character references decoded and made absolute against the page.
std::string correct_link(std::string_view raw, std::string_view page_url, const Url* base);

/// A link that is made absolute by putting it after the address of the site or of the folder of the page (see
/// page_prefixes): a path of plain chars with nothing to resolve in it (no "." or ".." names, no "//", no
/// percent-escapes), that starts with "/" or with a name. link is not empty.
bool is_plain_path(std::string_view link);

/// What a plain path is put after to be made absolute against base: the address of the site ("https://example.com"
/// for "/a/b") and of the folder of the page ("https://example.com/dir/" for "a/b"); none when such a link cannot be
/// put after it.
void page_prefixes(const Url& base, std::optional<std::string>& site, std::optional<std::string>& folder);

/// A decoded link that has no scheme made absolute against base, as .NET's Uri(base, link) writes it; none when it
/// cannot be resolved.
std::optional<std::string> resolve_relative(std::string_view link, const Url& base);

} // namespace fasthtmlparser::detail
