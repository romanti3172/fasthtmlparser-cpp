# fasthtmlparser (C++)

[![CI](https://github.com/romanti3172/fasthtmlparser-cpp/actions/workflows/ci.yml/badge.svg)](https://github.com/romanti3172/fasthtmlparser-cpp/actions/workflows/ci.yml)

C++20 port of [z3l.FastHtmlParser](https://github.com/romanti3172/z3l.FastHtmlParser): a fast HTML / XML parser for
scraping, with **XPath 1.0** and **CSS selectors**. It is built for extracting data, not for building a DOM: a page
becomes a flat list of tags that hold only positions in the source. Text, attributes and entities are read when you
ask for them, and a value that needs no decoding is a `std::string_view` of the page.

**[fasthtmlparser.com](https://fasthtmlparser.com)** · [Documentation](https://fasthtmlparser.com/docs) · [Benchmarks](#benchmarks) · [License](#license)

## Features

- **CSS selectors and XPath 1.0**: `doc.css(...)`, `doc.xpath(...)`, compiled and cached.
- **Text as a reader sees it**, attributes decoded, links made absolute.
- **Forms** as a browser submits them: `form.fields(std::nullopt)`.
- **HTML to Markdown** with tables, lists and code blocks: `doc.markdown()`.
- **HTML sanitizer** for untrusted markup: `doc.sanitize()`.
- **JSON-LD**: the schema.org products, prices and articles of a page: `doc.json_ld()`.
- **The same results** as the .NET original and the ports to [other languages](https://fasthtmlparser.com/#languages), checked on the same test pages.
- Article extraction (Readability) is not in this port.

## Install

C++20, no dependencies; tested with MSVC, gcc and clang (CI on Windows and Linux; std::pmr, floating-point `std::to_chars`, `<bit>`). CMake:

```cmake
include(FetchContent)
FetchContent_Declare(fasthtmlparser GIT_REPOSITORY https://github.com/romanti3172/fasthtmlparser-cpp.git GIT_TAG v1.10.0)
FetchContent_MakeAvailable(fasthtmlparser)
target_link_libraries(app PRIVATE fasthtmlparser::fasthtmlparser)
```

or `cmake --install` it and `find_package(fasthtmlparser CONFIG REQUIRED)` (the install exports the
`fasthtmlparser::fasthtmlparser` target and a package config, as vcpkg and Conan recipes expect).

## Quick start

```cpp
#include <fasthtmlparser/fasthtmlparser.hpp>
#include <iostream>

int main() {
    std::string html = R"(<article class="book"><h3><a href="b/1">A Light in the Attic</a></h3><p class="price">£51.77</p></article>)";
    auto doc = fhp::Document::parse(html, "https://example.com/");

    for (fhp::Node book : doc.css("article.book")) {
        auto link = book.css_first("h3 a");
        std::cout << link->text() << ' ' << link->href() << ' ' << book.css_first("p.price")->text() << '\n';
    }
    std::cout << doc.markdown() << '\n';
}
```

## Documentation

- [Documentation](https://fasthtmlparser.com/docs) and [guides](https://fasthtmlparser.com/guides): HTML to Markdown, article
  extraction, JSON-LD.
- Try it without installing: [the tag tree, CSS and XPath of any page](https://fasthtmlparser.com/#try), [a page as Markdown](https://htmltomarkdown.fasthtmlparser.com).
- Below: [the API in one page](#the-api-in-one-page), [forms](#forms), [markdown](#markdown), [sanitizing HTML](#sanitizing-html), [structured data (JSON-LD)](#structured-data-json-ld),
  [benchmarks](#benchmarks).

## The API in one page

```cpp
#include <fasthtmlparser/fasthtmlparser.hpp>

auto doc = fhp::Document::parse(page, "https://example.com/catalog/"); // or Document::parse(page)

// CSS selectors, as querySelectorAll / querySelector / matches
for (fhp::Node pod : doc.css("article.product_pod")) {
    auto title = pod.css_first("h3 a")->attr("title");   // "A Light in the Attic"
    auto price = pod.css_first("p.price_color")->text(); // "£51.77"
}
doc.css_first("article")->css("> h3"); // the children of the article

// XPath 1.0
doc.xpath_value("//dt[.='Price']/following-sibling::dd[1]"); // "£51.77"
doc.xpath_values("//a[contains(@href, 'b/')]/@href");        // {"b/1"}
doc.xpath_value("count(//p)");                                // "2"

// compile once, reuse on any number of pages and threads; compiling never throws
auto titles = fhp::XPathQuery::compile("//article//h3/a/@title");
if (!titles) std::cerr << titles.error();
titles->values(doc);
auto prices = fhp::CssQuery::compile("p.price_color");
prices->all(doc);

// search by name, class, id, attribute, text: a Query holds views, searching allocates nothing
auto pod = doc.find(fhp::by(fhp::Tag::ARTICLE).class_name("product_pod"));
pod->find(fhp::by(fhp::Tag::P).class_name("price_color"))->text();
doc.find(fhp::by_name("my-widget").class_name("x")); // any name works as a string

// one-call shortcuts (find_by_name_*, find_all_by_name_*, is_name_*, parent_by_name, next_sibling_by_name, ...)
auto dt = doc.find_by_name_text(fhp::Tag::DT, "Price");
dt->next_sibling_by_name(fhp::Tag::DD)->text(); // "£51.77"

// reading a tag
fhp::Node a = *doc.css_first("h3 a");
a.text();                      // visible text, entities decoded
a.attr(fhp::attr::TITLE);      // decoded value; attr_raw(): as written
a.href();                      // "https://example.com/catalog/b/1"; src() for src
a.source();                    // R"(a href="b/1" title="A Light in the Attic")": the opening tag without '<' and '>'
a.name(); a.depth(); a.pos();  // "a", 4, byte offsets of '<' and the last '>'
doc.find(fhp::by(fhp::Tag::BODY))->text_line_breaks(); // block elements → lines

// navigation
a.parent(); a.parent_by_name(fhp::Tag::ARTICLE); pod->children(); dt->next_sibling(); a.next(); a.previous();

// every attribute, as a browser reads them: names in lower case, values decoded, of duplicates the first
for (const fhp::TagAttribute& at : a.attributes()) { /* at.name, at.value, at.body (as written), at.has_value */ }
```

### Forms

`Node::form()` gives the form a tag is or belongs to (the `<form>` itself, the form named by `form="id"`, or the
nearest enclosing one); `Document::forms()` and `Node::forms()` list them. A `Form` gives what a browser would send:

```cpp
auto doc = fhp::Document::parse(login_page, "https://example.com/login");
fhp::Form form = doc.forms()[0];
form.action();   // "https://example.com/session": the action made absolute, or the page URL
form.method();   // "get" (the default), "post" or "dialog"
form.enctype();  // "application/x-www-form-urlencoded", "multipart/form-data" or "text/plain"
form.controls(); // the input, select, textarea and button tags of the form, in document order

auto button = doc.find(fhp::by(fhp::Tag::INPUT).attr("name", "btnSearch"));
for (const auto& [name, value] : form.fields(button)) { /* ... */ }
std::string body = fhp::form_urlencoded(form.fields(button)); // "__VIEWSTATE=%2FwEP...&btnSearch=Search"
```

`fields(submitter)` follows the HTML form-submission rules: controls without a name and disabled ones (also inside
`<fieldset disabled>`, except in its first `<legend>`) are left out; a checkbox or radio button is sent only when
checked, with its value or `on`, and of radio buttons with one name only the last checked one; a `select` sends its
selected options (one without `multiple`: the last selected one, or the first enabled one of a drop-down), an option
without `value` its text; a `textarea` its text; text fields drop line breaks, url and email are trimmed; every line
break is sent as CR LF. Submit buttons are sent only as the submitter (an image button as `name.x=0` and `name.y=0`);
file inputs are left out.

### Markdown

`Document::markdown()` gives a page, and `Node::markdown()` any part of it, as Markdown (CommonMark with the GitHub
tables, strikethrough and task lists): for a language model, a search index, a note to keep. The output is the same,
byte for byte, as `Markdown()` of the .NET version.

```cpp
auto doc = fhp::Document::parse(page, "https://example.com/blog/post");

std::string all = doc.markdown();                                 // the whole page
std::string article = doc.find(fhp::by(fhp::Tag::ARTICLE))->markdown(); // one part of it
std::string specs = doc.css_first("table.specs")->markdown();      // "| Name | Value |\n| --- | --- |\n| ..."

// only the text and its structure: less to read for a language model
std::string text = doc.find(fhp::by(fhp::Tag::MAIN))->markdown({.links = false, .images = false});

fhp::html_to_markdown("<h2>Title</h2><p>Some <b>bold</b> text</p>"); // "## Title\n\nSome **bold** text"
```

- Headings, paragraphs, line breaks, emphasis, strikethrough, quotes, rules, nested lists (numbered from their `start`,
  task lists with checkboxes), definition lists, code spans, code blocks with their language (`class="language-…"`),
  links and images with their titles.
- A table of data becomes a GitHub table: `colspan` and `rowspan` keep the columns in place, and a table without a
  heading row gets an empty one. A table that only lays out a page (a table inside it, a single column,
  `role="presentation"`) is written as the blocks in its cells.
- Only what a browser shows: `head`, `script`, `style`, `noscript`, `template`, comments, `svg` and form controls are
  left out. A tag asked for directly (`title`) still gives its text.
- Links and images are absolute when the document has a page URL, the same addresses as `href()` / `src()` give. An
  image that a script loads on scroll is taken from `data-src` (`data-lazy-src`, `data-original`); a link without an
  address, with `#` or with a script is written as its text. `MarkdownOptions{.links = false}` keeps only the text of
  links, `.images = false` leaves images out.
- Text gets a backslash only where Markdown would read it as its own: `snake_case`, `2 * 3`, `[1]` and `AT&T` stay as
  they are; `*text*`, or a line that starts with `#`, `-` or `1.`, is escaped.
- The Markdown renders as the page reads: emphasis that Markdown would not take for emphasis (`**Note:**text`) gets an
  empty comment next to it, two lists in a row get different markers, a link around several blocks becomes a link in
  each of them.
- One pass over the parsed tags, linear time on any markup (nesting is indented up to 32 levels, 64 chars; padding of
  uneven tables is bounded). Lines end with LF; the result has no line break at its start or end, `""` when nothing is
  shown.

A conversion takes about 150 μs for books.toscrape.com (51 KB, 20 books with their links and images) and 105 μs
without links and images (gcc 16, Release; `bench/` has the rows `markdown ...`).

### Sanitizing HTML

`Document::sanitize()` makes untrusted HTML safe to put in a page (comments, posts, e-mails, scraped content): only
the allowed tags, attributes, URL schemes and CSS properties are kept. `Node::sanitize()` does it for one tag with its
content, `sanitize_html()` for a fragment. The output is the same, byte for byte, as `Sanitize()` of the .NET version.

```cpp
std::string safe = fhp::sanitize_html(user_html);
fhp::sanitize_html("<p onclick=\"steal()\">Hi <script>alert(1)</script><a href=\"javascript:x()\">me</a></p>");
// "<p>Hi <a>me</a></p>"

// with the page URL, relative links and images are made absolute
auto doc = fhp::Document::parse(page, "https://example.com/post");
fhp::SanitizeOptions options;
options.link_rel = "nofollow noopener";       // every kept link gets this rel
options.allowed_attributes.erase("style");
options.allowed_tags.insert("iframe");        // video embeds
options.removed_with_content.erase("iframe");
std::string comment = doc.find(fhp::by(fhp::Tag::ARTICLE))->sanitize(options);
```

- The result is written anew, never copied: kept tags by their lower-case names with their kept attributes in double
  quotes, text and attribute values decoded and escaped, every opened element closed (where a browser would end it).
  Comments, end tags without a start and broken markup give nothing; of attributes of the same name the first is kept.
- Scripts, event handlers (`on*`), `srcdoc`, `javascript:` and every other URL whose scheme is not allowed, CSS with
  `url()`, `expression()`, a comment or a backslash, and the tags whose content a browser does not read as HTML
  (`script`, `style`, `template`, `noscript`, `xmp`, `plaintext`, `svg`, `math`, ...) or that change how the page is
  read (`base`, `meta`, `link`) are never written, whatever the options say.
- A tag that is not allowed is left out and its text stays; script, style, form controls, frames, objects, media and
  `title` are left out with their content.
- `SanitizeOptions` has the sets `allowed_tags`, `allowed_attributes`, `url_attributes`, `allowed_schemes` (http,
  https, mailto, tel), `allowed_css_properties` and `removed_with_content`, each starting with the defaults (the
  `default_...()` functions) and ignoring case; `allow_data_attributes` (`data-*`), `allow_data_images` (`data:image/`
  png, gif, jpeg, webp, avif, bmp, ico in `img src`; not svg), `absolute_urls` (default true) and `link_rel`. `srcset`
  is checked URL by URL.
- A page that starts with `<?xml` is sanitized as HTML, as a browser will read the result.
- One pass over the parsed tags, linear time on any markup (100,000 nested elements: milliseconds).

Sanitizing books.toscrape.com (51 KB, with its page URL) takes about 165 μs, parsing it and sanitizing it as a
fragment about 200 μs (gcc 16, Release; `bench/` has the rows `sanitize ...`).

### Structured data (JSON-LD)

`Document::json_ld()` reads the `<script type="application/ld+json">` blocks of a page: the products, offers,
breadcrumbs, articles and organizations it describes for search engines. `json_ld(html, url)` parses the page on the
way. The items, the values of the getters and the errors are the same as `JsonLd()` of the .NET version gives.

```cpp
auto data = fhp::Document::parse(html, "https://shop.example.com/p/1").json_ld();

if (auto product = data.find("Product")) {        // at the top, in "@graph" or inside another item
    auto offer = product->get_item("offers");
    std::optional<std::string> name = product->get_string("name");
    std::optional<fhp::Decimal> price = offer ? offer->get_decimal("price") : std::nullopt; // price->to_string()
    std::optional<std::string> image = product->get_url("image"); // absolute, from a string or an ImageObject
}
if (auto crumbs = data.find("BreadcrumbList"))
    for (const fhp::StructuredItem& crumb : crumbs->get_items("itemListElement"))
        std::cout << crumb.get_string("name").value_or("") << "\n";
```

- `items()` are the items at the top of the blocks (arrays and `"@graph"` opened, an object with only `"@context"` is
  none); `find` / `find_all` find a type at any depth (without the schema.org prefix and the case: `"product"` finds
  `"https://schema.org/Product"`), `find_by_id` and `get_items` follow `{"@id"}` references. An item has `types()`
  (prefix taken off), `id()`, `position()` (the byte offset of its `<script`), `is(type)`, `has(property)` and
  `value()`, the item itself as a `JsonValue`.
- The getters take the different ways sites write one thing: `1990`, `"1990"` and `"1 990,50"` give the same
  `get_decimal` (a `Decimal`: 28-29 digits, no floating point rounding, `to_string()` as .NET writes it, `to_double()`),
  a value or an array of them, a value object (`{"@value": ...}`), entities in strings decoded (`&amp;amp;`,
  `&amp;nbsp;`); `get_strings` and `get_urls` give all of them.
- A block that is not JSON is read again with the usual mistakes put right (raw line breaks and bad escapes in strings,
  `\'`, trailing commas and semicolons, comments, `<!-- -->` and CDATA, several objects in one block with or without
  commas, the whole block escaped as HTML); what still fails is in `errors()` with the position of its block.
- `JsonValue` is the JSON reader of the library (no dependencies): it accepts and rejects what System.Text.Json does
  with the options of the .NET version (trailing commas, comments, a depth of 64, no NaN), keeps numbers as written,
  the order of the members and members given twice (`find` gives the last one, as .NET). `JsonValue::parse` reads one
  value.
- A `StructuredData` and its items keep their own copy of the data: they outlive the document, are cheap to copy and
  can be read from any number of threads.

Reading the JSON-LD of a parsed page takes about 4 μs for books.toscrape.com with a product block (51 KB), 10 μs for a
BBC News page (374 KB) and 60 μs for a New York Times article (922 KB), up to about 150 μs for a Nike product page
(797 KB, its variants in large blocks); parsing the page costs more than that (gcc 16, Release; `bench/` has the rows
`json-ld ...`, and `FHP_BENCH_JSONLD=<folder>` adds the `jsonld-*.html` pages of a folder).

A `Node` is a small handle (the document and an index), cheap to copy. A missing tag is an empty
`std::optional<Node>`, a missing value is `""`. Decoded values are `CowString`: a view of the page when there is
nothing to decode, an owned string otherwise (`.view()`, `.str()`, it compares with strings). Every view is valid as
long as its `Document`; moving a `Document` keeps them valid (its data lives on the heap).

The string methods (`css`, `xpath`, ...) compile and cache the query and throw `std::invalid_argument` on an invalid
one; `CssQuery::compile` / `XPathQuery::compile` return a `Compiled<T>` with the query or the error message instead.
`XPathQuery::nodes` throws `std::logic_error` on an expression that gives a number or string (check `is_node_set()`,
or use `values` / `value`). Nothing throws while parsing or reading values (except `std::bad_alloc`).

Memory: `Document::parse(page, url, mr)` takes all the memory of the document (the copy of the page, the tag list,
custom names) from a `std::pmr::memory_resource`, so a `std::pmr::monotonic_buffer_resource` over a reused buffer
makes it an arena. `Document::parse_view` reads the page in place without copying it (the page must outlive the
document). The parser keeps its scratch buffers per thread; each XPath evaluation keeps its node-sets in an arena on
the stack.

Queries: `by(Tag::DIV)`, `by_name("custom-tag")` or `any()`, then `.class_name`, `.id`, `.attr`, `.text`,
`.id_starts_with`, `.text_starts_with`, `.body`, `.body_starts_with`, `.source`. The shortcuts take a `Tag` or any
name as a string. `Tag::*` and `attr::*` cover about 250 tag and 230 attribute names (HTML, SVG, MathML, RSS, Atom,
sitemap).

CSS: type, `*`, `#id`, `.class`, attribute selectors with all operators and the `i` / `s` flags, the four combinators,
selector lists, `:first-child`, `:last-child`, `:only-child`, `:*-of-type`, `:nth-child(An+B [of S])` and its relatives,
`:not()`, `:is()`, `:where()`, `:has()`, `:empty`, `:root`, `:scope`, `:link`, `:checked`, `:disabled`, `:enabled`,
`:required`, `:optional`, `:contains("text")`. XPath: all axes except namespace, predicates, `|`, the operators and all
XPath 1.0 functions, plus `ends-with()`, `lower-case()`, `upper-case()`. HTML rules apply: names are case-insensitive,
the string-value of an element is its visible text, attribute values and text are decoded.

A `Document` is read-only and can be used from any number of threads at once.

## Same results as the .NET version

`ctest` (or `build/tests/fasthtmlparser_tests`) runs the conformance suite of the Rust port against
z3l.FastHtmlParser 1.4.1 (.NET) on 121 pages: the test fixtures, broken-markup snippets, edge cases, pages with end
tags left out or dropped at random, names upper-cased, pages cut off, saved with CR LF and with a lone CR.

- `tags as .NET`: every tag (16,643): names, parents, depths, positions (UTF-8 byte offsets), inner positions,
  visible text, text with line breaks, 10 attribute values, the opening tag source, next / previous tag and sibling,
  children, the resolved href and src, mailto: and tel: values, and the text after the tag must be identical.
- `compile as .NET` and `queries as .NET`: 569 queries. Whether each one compiles must be the same (119 are invalid);
  the XPath and CSS queries that compile are run on every page, on the document and from three tags of the page, and
  every CSS selector is also matched against every tag: 210,596 results, all identical.
- `no crash on mangled pages`: pages cut, spliced and sprinkled with markup, multi-byte text and invalid UTF-8; every
  method on every tag and a set of queries must run (`FASTHTML_FUZZ_ROUNDS=200` for a longer run).

- `markdown as .NET`: `markdown()` of every page (with links and images, without them, links only), `html_to_markdown`
  of its source (no page URL) and `markdown()` of up to six blocks per page, with and without links and images: 613
  pages, 647 blocks, about 1.25 MB of Markdown, all byte-identical. `tests/markdown_test.cpp` has the cases of the
  .NET Markdown tests and its hardening tests (linear time on hostile markup, pages cut anywhere, random markup).
- `sanitize as .NET`: `sanitize()` of every page with the default options and with the two option sets of the .NET
  tool (`SanitizeA`, `SanitizeB`: every switch used), `sanitize_html` of its source (no page URL) and `sanitize()` of up
  to six blocks per page: 613 pages, 647 blocks, about 4.9 MB of HTML, all byte-identical. `tests/sanitize_test.cpp`
  has the cases of the .NET sanitizer tests (XSS vectors, URLs, srcset, styles, options), its hardening tests (linear
  time on hostile markup) and random markup whose result has only allowed tags and attributes and does not change when
  sanitized again.
- `json-ld as .NET`: `json_ld()` of every page: the items with their types, ids, positions and values (compared as
  JSON, numbers as written), every getter of every property (`get_string`, `get_strings`, `get_decimal`, `get_url`,
  `get_urls`, `get_items`), `find_all` of every type and `find_by_id` of every id on the page, and the positions of the
  blocks that could not be read: 613 pages, all identical. `tests/json_ld_test.cpp` also has the cases of the .NET
  JSON-LD tests (hostile blocks within a time limit) and of the JSON reader and the decimal numbers; with
  `FHP_JSONLD_ORACLE=<folder>` it compares any pages with the dump of the .NET version next to them (`<name>.out.json`,
  the `jsonLd` object of `tools/conformance`): random blocks with every kind of mistake and real pages with JSON-LD
  were checked so.
- `attributes and forms as .NET`: `attributes()`, `forms()` (action, method, enctype, controls, the fields, and the
  fields with each control as the submitter) and `form()` of every tag, on the 121 pages above and on 492 feature
  pages (the HTML of the .NET feature tests): 613 pages, 13,310 tags with attributes, 204 forms, 873 tags with a
  form, all identical. The data in `testdata/features` comes from z3l.FastHtmlParser 1.9 through
  `tools/conformance` (see its README).

All pass with MSVC, gcc and clang, with the one documented exception of the other ports: on the page nested 600
levels deep the .NET result depends on the order of an unstable sort.

Intended differences, as in the other ports: `text_line_breaks` joins lines with `"\n"` on every OS, and a missing
value is `""` (or an empty optional for a tag) where the .NET version returns null. Links resolved against the page are
written as .NET's `System.Uri` writes them; absolute links are returned as written. Not emulated: what .NET does with
Windows file paths and `file:` links (`c:/x` and `\\server\share` become `file:///c:/x` and `file://server/share`
there, `FILE:///x` becomes `file:///x` in `get_url`), a link with the scheme of the page and no `//` (`https:/x`), a
one-letter scheme with nothing after it (`x:`) and `\\` alone; they are returned as written (or resolved as a path).
A `\uD800` escape in JSON that is not part of a pair reads as U+FFFD (.NET throws when such a string is read). A page
is read as UTF-8; invalid sequences are kept as bytes and read as U+FFFD where text is decoded.

## Benchmarks

Windows, MSVC 19.52, AMD Ryzen 7 3800X; full table in [`bench-results.md`](bench-results.md). The benchmark is its own
CMake project (`bench/`) that fetches [lexbor](https://github.com/lexbor/lexbor) 3.0.1 (the HTML5 parser behind
selectolax and PHP's `Dom\HTMLDocument`, with CSS selectors), [Gumbo](https://codeberg.org/gumbo-parser/gumbo-parser)
0.14.1 (no selectors: a walk over its tree) and [libxml2](https://gitlab.gnome.org/GNOME/libxml2) 2.15.4 (the parser
behind lxml and Nokogiri, with XPath). Every library must extract the same records before anything is timed
(`--check`). myhtml, lexbor's deprecated predecessor, is left out: its CMakeLists no longer configures with CMake 4.

Parse a page:

| Page | fasthtmlparser | lexbor | libxml2 | Gumbo |
|---|---:|---:|---:|---:|
| quotes, 11 KB | 16 μs | 114 μs | 310 μs | 695 μs |
| laptops, 38 KB | 49 μs | 363 μs | 992 μs | 2,113 μs |
| books, 51 KB | 57 μs | 336 μs | 958 μs | 2,833 μs |
| books x10, 510 KB | 566 μs | 4,633 μs | 9,098 μs | 28,642 μs |
| books without `</li>` `</p>` | 54 μs | 301 μs | 920 μs | 2,731 μs |

Scrape a page: parse and extract the records. Books: 20 × title, price, rating; quotes: 10 × text, author, tags.

| Task | fasthtmlparser | Other |
|---|---:|---:|
| books, `find` | 80 μs | Gumbo tree walk 2,849 μs |
| books, CSS | 80 μs | lexbor 377 μs |
| books, XPath | 127 μs | libxml2 1,241 μs |
| quotes, `find` | 37 μs | Gumbo tree walk 674 μs |
| quotes, CSS | 39 μs | lexbor 129 μs |

On these pages the port parses 6-8x faster than lexbor, 16-19x faster than libxml2 and 40-50x faster than Gumbo, and
scrapes 3-5x faster than lexbor with CSS and 10x faster than libxml2 with XPath. That is not a like-for-like
comparison of parsers: lexbor, Gumbo and libxml2 build a full DOM with the HTML5 (or, for libxml2, HTML4) tree
construction rules, while this parser keeps positions and reads values lazily. Taking the memory of a document from
a reused `std::pmr` arena or parsing without the copy of the page changes little (56 μs for books).

[sanblch/fasthtmlparser-cpp](https://github.com/sanblch/fasthtmlparser-cpp), an independent C++20 port by a reader
of the Habr article, is in the benchmark too (built from its sources at a pinned commit, same flags). Both extract the
same records; this port is faster on every task, 15-25% on parsing and on `find` / CSS scraping, 1.7x on XPath
(books: 51 against 60 μs to parse, 79 against 90 μs with `find`, 129 against 222 μs with XPath).

The Linux image `fhp-bench-cpp` (`docker build -f bench/Dockerfile -t fhp-bench-cpp .`) builds and tests the port
with the official `gcc:15` image and runs the same benchmark.

## Building

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build        # fetches doctest
cmake --install build --prefix <dir>
```

`-DFASTHTMLPARSER_BUILD_TESTS=OFF` builds the library alone (the default when it is a subproject).

## Layout

- `src/parse.cpp`: the scanner and the HTML5 optional-end-tag rules (port of `ParsingCore.cs`)
- `src/attributes.cpp`, `src/decode.cpp`, `src/text.cpp`: attributes, character references, visible text and text with
  line breaks
- `src/document.cpp`: `Document`, `Node`, `Query`, search and navigation; `src/links.cpp`: href / src, mailto:, tel:
- `src/css.cpp`: CSS selectors; `src/xpath.cpp`: XPath 1.0; `src/forms.cpp`: forms (port of `HtmlForm.cs`);
  `src/markdown.cpp`: HTML → Markdown (port of `Core/Markdown`); `src/sanitize.cpp`: the sanitizer (port of
  `Core/Sanitizer`); `src/json.cpp`: `JsonValue`, `Decimal` and the JSON reader; `src/json_ld.cpp`: JSON-LD (port of
  `Core/JsonLd` and the `Structured*` classes)
- `include/fasthtmlparser/tag.hpp`, `attr.hpp`, `src/entities.inc`, `src/unicode_tables.inc`: generated by
  `python tools/gen.py ../fasthtmlparser` from the tables of the Go port and the Unicode database
- `tests/`: doctest; `testdata/`: the pages and the .NET output (shared with the Rust port); `testdata/features`: the
  .NET output of the features, written by `tools/conformance`, the conformance tool of z3l.FastHtmlParser
- `bench/`: the benchmark, its own CMake project, so the library has no dependencies; `bench/Dockerfile`: the Linux
  image `fhp-bench-cpp`

## License

**Source-available.** Free for individuals and for companies with fewer than 100 people and under about USD 1 million
annual revenue, commercial use included. Larger organizations pay once: USD 1,000 for every z3l library, all versions
([commercial license](https://github.com/romanti3172/z3l.FastHtmlParser/blob/main/COMMERCIAL-LICENSE.md),
[pricing](https://fasthtmlparser.com/#pricing)).

The free part is the [PolyForm Small Business License 1.0.0](https://polyformproject.org/licenses/small-business/1.0.0)
(SPDX `PolyForm-Small-Business-1.0.0`) with additional permissions: see [LICENSE.md](LICENSE.md). It is not an
OSI open-source license.
