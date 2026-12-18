# Changelog

Releases before this file are described in the GitHub releases and tags of the repository.

## Unreleased

Bringing the port up to z3l.FastHtmlParser 1.9 (to be released as 1.10.0 with the .NET version and the other ports).

### Added

- `Node::attributes()`: every attribute of a tag in source order, as a browser reads them: names in lower case, values
  decoded, of duplicate names only the first. Each `TagAttribute` has `name`, `value`, `body` (as written) and
  `has_value`. `attrs()` (raw names and values) stays as it was.
- Forms: `Node::form()`, `Document::forms()`, `Node::forms()`; `Form` has `action()`, `method()`, `enctype()`,
  `controls()` and `fields(submitter)`: the name / value pairs a browser submits, by the HTML form-submission rules
  (disabled controls and fieldsets, checkboxes and radio buttons, selects, textareas, `form="id"`, the submitter,
  image buttons, CR LF line breaks). `form_urlencoded()` writes the pairs as an `application/x-www-form-urlencoded`
  body in their order.
- `Document::markdown()`, `Node::markdown()` and `html_to_markdown()`: a page, a tag with its content or an HTML
  fragment as Markdown (CommonMark with the GitHub tables, strikethrough and task lists), byte for byte as `Markdown()`
  of the .NET version: headings, lists (task lists, definition lists), quotes, code spans and fenced code blocks with
  their language, tables with `colspan` / `rowspan`, links and images made absolute (lazy images from `data-src`),
  escaping only where Markdown would read a char as its own. `MarkdownOptions{.links, .images}`. One pass over the
  tags, linear time on any markup. Checked on the 613 pages of the .NET Markdown data (page, no links / no images,
  links only, the fragment, six blocks per page) and with the cases of the .NET Markdown and hardening tests
  (`tests/markdown_test.cpp`); the benchmark times the conversion.
- `Document::sanitize()`, `Node::sanitize()` and `sanitize_html()`: untrusted HTML made safe to put in a page, byte
  for byte as `Sanitize()` of the .NET version: only the allowed tags, attributes, URL schemes and CSS properties are
  kept, everything written anew (lower-case names, double-quoted and escaped values, every element closed); event
  handlers, `srcdoc`, `javascript:` and other schemes that are not allowed, CSS with `url()` or `expression()`, and
  `script`, `style`, `template`, `svg`, `math` and the other tags whose content a browser does not read as HTML are
  never written. `SanitizeOptions` with the sets of the .NET version (`NameSet`: case is ignored) and
  `allow_data_attributes`, `allow_data_images`, `absolute_urls`, `link_rel`. Relative links are made absolute with the
  page URL. One pass over the tags, linear time on any markup. Checked on the 613 pages of the .NET Sanitize data
  (default options and the tool's `SanitizeA` / `SanitizeB`, the fragment, six blocks per page) and with the cases of
  the .NET sanitizer and hardening tests and a random-markup idempotence check (`tests/sanitize_test.cpp`); the
  benchmark times it.
- Conformance with the .NET version for these features (`tests/features_test.cpp`) on 613 pages, and the cases of the
  .NET form and attribute tests (`tests/forms_test.cpp`). `tools/conformance` is a copy of the conformance tool of
  z3l.FastHtmlParser, and `testdata/features` holds the .NET data of all features (Markdown, Sanitize and JSON-LD
  too, for the next stages).

### Fixed

- `href()`, `src()` and the form action resolve relative links as .NET's `System.Uri` does where net/url (which the
  resolution follows) differs; the Markdown data found these: `!`, `'`, `(`, `)`, `*`, `[` and `]` in a path that has
  a space are written as they are (`/a b/c(d)`, was `c%28d%29`); a link with a control char or with a `:` in its
  first segment and no scheme (`jav&#x09;ascript:x`, `java script:x`) is resolved as a relative path, its control
  chars kept as written (it was returned unresolved); on an http(s) page a backslash in the path of a relative link
  is a slash (`a\b` is `a/b`), and `%5C` stays escaped.
- A relative link `#` (or any link ending in an empty fragment) keeps its `#` as .NET's `System.Uri` does
  (`page?q#`); it took the fragment of the page URL (the Sanitize data found it).
