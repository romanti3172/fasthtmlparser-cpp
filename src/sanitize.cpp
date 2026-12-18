// Sanitize(): the allowed part of a document written anew, in one pass over the tag list.
//
// Nothing of the input is copied as it is: a kept tag is written by its lower-case name with its kept attributes in
// double quotes (their values decoded, checked and escaped), every text is decoded and escaped, comments and what is
// left of markup in the text (end tags, a tag cut off) are dropped, and every element that is opened is closed where
// the parser ended it. A browser therefore reads the result as it was written, whatever the parser made of the input:
// the result has only allowed tags, and no text in it can start markup.
//
// Port of SanitizerWriter.cs / SanitizerPolicy.cs from z3l.FastHtmlParser; positions are byte offsets into the UTF-8
// source, where .NET counts UTF-16 chars (the result is the same: every rule looks at ASCII or whole chars).

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "chars.hpp"
#include "document_data.hpp"
#include "links.hpp"

namespace fasthtmlparser {

namespace {

NameSet names(std::initializer_list<const char*> list) {
    NameSet set;
    for (const char* s : list) set.emplace(s);
    return set;
}

} // namespace

const NameSet& SanitizeOptions::default_tags() {
    static const NameSet set = names({
        "a", "abbr", "acronym", "address", "area", "article", "aside", "b", "bdi", "bdo", "big", "blockquote", "br",
        "caption", "center", "cite", "code", "col", "colgroup", "data", "dd", "del", "details", "dfn", "dir", "div",
        "dl", "dt", "em", "figcaption", "figure", "font", "footer", "h1", "h2", "h3", "h4", "h5", "h6", "header",
        "hgroup", "hr", "i", "img", "ins", "kbd", "li", "main", "map", "mark", "menu", "nav", "ol", "p", "picture",
        "pre", "q", "rp", "rt", "ruby", "s", "samp", "section", "small", "source", "span", "strike", "strong", "sub",
        "summary", "sup", "table", "tbody", "td", "tfoot", "th", "thead", "time", "tr", "tt", "u", "ul", "var", "wbr",
    });
    return set;
}

const NameSet& SanitizeOptions::default_attributes() {
    static const NameSet set = names({
        "abbr", "align", "alt", "axis", "bgcolor", "border", "cellpadding", "cellspacing", "cite", "class", "clear",
        "color", "cols", "colspan", "compact", "coords", "datetime", "dir", "face", "headers", "height", "href",
        "hreflang", "hspace", "id", "lang", "nowrap", "open", "rel", "rev", "reversed", "rowspan", "rules", "scope",
        "shape", "size", "sizes", "span", "src", "srcset", "start", "style", "summary", "target", "title", "type",
        "usemap", "valign", "value", "vspace", "width",
    });
    return set;
}

const NameSet& SanitizeOptions::default_url_attributes() {
    static const NameSet set = names({
        "action", "background", "cite", "data", "formaction", "href", "icon", "longdesc", "manifest", "ping",
        "poster", "profile", "src", "srcset", "usemap", "xlink:href",
    });
    return set;
}

const NameSet& SanitizeOptions::default_schemes() {
    static const NameSet set = names({"http", "https", "mailto", "tel"});
    return set;
}

const NameSet& SanitizeOptions::default_css_properties() {
    static const NameSet set = names({
        "background-color", "border", "border-bottom", "border-bottom-color", "border-bottom-style",
        "border-bottom-width", "border-collapse", "border-color", "border-left", "border-left-color",
        "border-left-style", "border-left-width", "border-radius", "border-right", "border-right-color",
        "border-right-style", "border-right-width", "border-spacing", "border-style", "border-top", "border-top-color",
        "border-top-style", "border-top-width", "border-width", "caption-side", "clear", "color", "direction",
        "display", "float", "font", "font-family", "font-size", "font-style", "font-variant", "font-weight", "height",
        "letter-spacing", "line-height", "list-style-position", "list-style-type", "margin", "margin-bottom",
        "margin-left", "margin-right", "margin-top", "max-height", "max-width", "min-height", "min-width", "padding",
        "padding-bottom", "padding-left", "padding-right", "padding-top", "table-layout", "text-align",
        "text-decoration", "text-indent", "text-transform", "unicode-bidi", "vertical-align", "white-space", "width",
        "word-break", "word-spacing", "word-wrap",
    });
    return set;
}

const NameSet& SanitizeOptions::default_removed_with_content() {
    static const NameSet set = names({
        "applet", "audio", "button", "canvas", "datalist", "embed", "frame", "frameset", "iframe", "math",
        "noembed", "noframes", "noscript", "object", "plaintext", "script", "select", "style", "svg", "template",
        "textarea", "title", "video", "xmp",
    });
    return set;
}

namespace detail {
namespace {

/// The options read once per call: the known tags as flags by Tag.
struct Policy {
    const SanitizeOptions& o;
    std::array<bool, tag_count> allowed{};
    std::array<bool, tag_count> removed{};
    std::string_view link_rel; // empty: none

    explicit Policy(const SanitizeOptions& options) : o(options) {
        for (const std::string& name : o.allowed_tags)
            if (int k = lookup_tag(name); k >= 0) allowed[k] = true;
        for (const std::string& name : o.removed_with_content)
            if (int k = lookup_tag(name); k >= 0) removed[k] = true;
        // Never written, whatever the options say: a browser does not read their content as HTML (raw text, foreign
        // content, a template), or they change how the rest of the page is read (base, meta, link).
        for (Tag t : {Tag::SCRIPT, Tag::STYLE, Tag::TEMPLATE, Tag::NOSCRIPT, Tag::NOEMBED, Tag::NOFRAMES, Tag::XMP,
                      Tag::PLAINTEXT, Tag::BASE, Tag::META, Tag::LINK, Tag::FRAME, Tag::FRAMESET, Tag::SVG, Tag::MATH,
                      Tag::COMMENT, Tag::DOCTYPE, Tag::XML_DECLARATION, Tag::LISTING})
            allowed[t.index()] = false;
        link_rel = trim(o.link_rel);
    }

    /// Whether a custom tag (a name not in Tag) is kept: it is in the set and is a plain name.
    bool allows_custom(std::string_view name) const {
        if (!o.allowed_tags.contains(name)) return false;
        for (char c : name)
            if (!(is_alnum(static_cast<unsigned char>(c)) || c == '-')) return false;
        return !name.empty() && is_ascii_alpha(static_cast<unsigned char>(name[0]));
    }
};

bool is_table_part(int key) noexcept {
    return key == Tag::TR.index() || key == Tag::TD.index() || key == Tag::TH.index() || key == Tag::TBODY.index() ||
           key == Tag::THEAD.index() || key == Tag::TFOOT.index() || key == Tag::CAPTION.index() ||
           key == Tag::COL.index() || key == Tag::COLGROUP.index();
}

bool is_attribute_name(std::string_view name) noexcept {
    if (name.empty() || !is_ascii_alpha(static_cast<unsigned char>(name[0]))) return false;
    for (char c : name)
        if (!(is_alnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ':' || c == '.')) return false;
    return true;
}

bool contains_ignore_case(std::string_view s, std::string_view sub) noexcept {
    if (sub.size() > s.size()) return false;
    for (std::size_t i = 0; i + sub.size() <= s.size(); ++i)
        if (eq_ignore_ascii_case(s.substr(i, sub.size()), sub)) return true;
    return false;
}

/// As a browser reads a URL: no leading and trailing C0 controls and spaces.
std::string_view trim_controls(std::string_view s) noexcept {
    std::size_t start = 0, end = s.size();
    while (start < end && static_cast<unsigned char>(s[start]) <= ' ') ++start;
    while (end > start && static_cast<unsigned char>(s[end - 1]) <= ' ') --end;
    return s.substr(start, end - start);
}

enum class SchemeKind { relative, present, invalid };

/// A scheme is letters, digits, '+', '-' and '.' after a letter, up to a ':' that comes before any '/', '?' or '#'.
/// A ':' there after anything else makes the URL invalid here (left out), so no browser can read a scheme in it.
SchemeKind scheme_of(std::string_view url, std::size_t& colon) noexcept {
    colon = npos;
    bool plain = is_ascii_alpha(static_cast<unsigned char>(url[0]));
    for (std::size_t i = 0; i < url.size(); ++i) {
        char c = url[i];
        if (c == ':') {
            colon = i;
            return plain && i > 0 ? SchemeKind::present : SchemeKind::invalid;
        }
        if (c == '/' || c == '?' || c == '#') return SchemeKind::relative;
        if (!(is_alnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.')) plain = false;
    }
    return SchemeKind::relative;
}

bool is_data_image(std::string_view url) noexcept {
    static constexpr std::string_view types[] = {"image/png",  "image/gif", "image/jpeg",   "image/jpg",
                                                 "image/webp", "image/avif", "image/bmp", "image/x-icon",
                                                 "image/vnd.microsoft.icon"};
    std::string_view rest = url.substr(5);
    for (std::string_view type : types)
        if (starts_with_ignore_ascii_case(rest, type) && rest.size() > type.size() &&
            (rest[type.size()] == ';' || rest[type.size()] == ','))
            return true;
    return false;
}

bool is_css_name(std::string_view name) noexcept {
    for (char c : name)
        if (!(is_ascii_alpha(static_cast<unsigned char>(c)) || c == '-')) return false;
    return true;
}

bool is_plain_css_value(std::string_view value) noexcept {
    int singles = 0, doubles = 0;
    for (std::size_t i = 0; i < value.size();) {
        unsigned char b = static_cast<unsigned char>(value[i]);
        if (b < 0x80) {
            ++i;
            if (is_alnum(b)) continue;
            switch (b) {
            case ' ': case '#': case '%': case '.': case ',': case '(': case ')': case '-': case '+': case '!':
            case '/': case '_':
                continue;
            case '\'':
                ++singles;
                continue;
            case '"':
                ++doubles;
                continue;
            default:
                return false;
            }
        }
        Utf8Char ch = decode_utf8(value, i);
        if (!is_letter(ch.c)) return false; // a font name in another script; .NET sees a char above U+FFFF as two surrogates
        i += ch.size;
    }
    if ((singles & 1) != 0 || (doubles & 1) != 0) return false;
    if (value.find("/*") != npos) return false;
    static constexpr std::string_view forbidden[] = {"url",      "image",    "expression", "element(",  "paint(",
                                                     "binding",  "behavior", "javascript", "vbscript", "src("};
    for (std::string_view f : forbidden)
        if (contains_ignore_case(value, f)) return false;
    return true;
}

/// The bytes Text and the attribute values look for: '<', '&', '>', CR, and 0xC2 (the first byte of U+00A0).
struct SpecialBytes {
    std::array<bool, 256> text{};
    std::array<bool, 256> attribute{};
    SpecialBytes() {
        for (int c : {int('<'), int('&'), int('>'), int('\r'), 0xC2}) text[c] = true;
        for (int c : {int('&'), int('<'), int('>'), int('"'), 0, 0xC2}) attribute[c] = true;
    }
};
const SpecialBytes special;

class Writer {
public:
    Writer(const DocumentData& d, const Policy& policy, std::size_t capacity)
        : d_(d), src_(d.source), policy_(policy), open_by_key_(tag_count, 0) {
        out_.reserve(std::clamp<std::size_t>(capacity, 256, std::size_t(1) << 20));
    }

    std::string take() { return std::move(out_); }

    /// src[start..end]: first is the first tag that starts in it.
    void write(std::size_t first, long long start, long long end) {
        std::size_t count = d_.nodes.size();
        long long size = static_cast<long long>(src_.size());
        if (end >= size) end = size - 1;
        if (start > end) return;

        std::size_t base_frames = frames_.size();
        long long pos = start;

        for (std::size_t i = first; i < count; ++i) {
            const NodeData& node = d_.nodes[i];
            long long tag_start = node.start;
            if (tag_start > end) break;

            while (frames_.size() > base_frames && frames_.back().end < tag_start) pos = close(pos);
            text(pos, tag_start);

            bool container = node.inner_start > 0 && node.inner_end > 0;
            pos = container ? node.inner_start : static_cast<long long>(node.end) + 1;

            int key = node.key;
            bool skip;
            std::string_view custom = key >= 0 ? std::string_view() : d_.name(i);
            if (!is_element(d_, i)) {
                skip = true;
            } else if ((key >= 0 ? policy_.allowed[key] : policy_.allows_custom(custom)) &&
                       (open_tables_ > 0 || !is_table_part(key))) {
                std::string_view name = key >= 0 ? tag_names[key] : custom;
                end_implied(key, base_frames);
                open_tag(name, key, i);

                if (is_void_tag(key)) {
                    skip = true; // nothing is written inside a void element
                } else if (container) {
                    frames_.push_back({node.end, node.inner_end, key, name, false});
                    if (key >= 0) ++open_by_key_[key];
                    if (key == Tag::TABLE.index()) ++open_tables_;
                    skip = false;
                } else {
                    // not closed and with no content (<p> at the end of the page, <div/>): closed right away
                    end_tag(name);
                    skip = true;
                }
            } else {
                // left out; its content stays unless it is one of the tags removed with it
                skip = key >= 0 ? policy_.removed[key] : policy_.o.removed_with_content.contains(custom);
            }

            if (skip) {
                long long node_end = node.end;
                pos = std::max(pos, node_end + 1);
                while (i + 1 < count && d_.nodes[i + 1].start <= node_end) ++i;
            }
        }

        while (frames_.size() > base_frames) pos = close(pos);
        text(pos, end + 1);
    }

private:
    struct Frame {
        long long end, inner_end;
        int key;
        std::string_view name;
        bool closed; // its end tag is already written: a tag the browser ends there was written inside it
    };

    // How many open elements end_implied looks through for the one to end. The parser nests at most 512 deep; the
    // bound keeps markup nested deeper than that, or open elements that are not nested (thousands of unclosed
    // <font>), from making the pass quadratic.
    static constexpr std::size_t max_implied_scan = 1024;

    const DocumentData& d_;
    std::string_view src_;
    const Policy& policy_;
    std::string out_;
    std::vector<Frame> frames_;
    int open_tables_ = 0;           // written <table> elements that are open: the parts of a table are kept only in one
    std::vector<int> open_by_key_;  // per Tag, the written elements that are open and not ended early
    // what a plain path is put after to make it absolute, see absolute(); read at the first one
    mutable bool prefixes_read_ = false, prefix_allowed_ = false;
    mutable std::optional<std::string> site_, folder_;
    std::unordered_map<std::string, std::uint8_t> attribute_flags_; // see attribute_flags
    std::string lower_;

    void end_tag(std::string_view name) {
        out_ += "</";
        out_ += name;
        out_ += '>';
    }

    /// Writes the end tags that a browser puts before a tag of key: a block ends an open <p>, an <li> the open <li>,
    /// with the elements inside them. The parser ended them already, unless a tag between them that stops the rule
    /// (a <td> out of a table, a <button>) is left out of the result: then they are ended here, as a browser that
    /// reads the result will end them.
    void end_implied(int key, std::size_t base_frames) {
        ImpliedRule p, own;
        implied_ends(key, p, own);
        if (p.targets && any_open(p)) end_implied(p, base_frames);
        if (own.targets && any_open(own)) end_implied(own, base_frames);
    }

    /// Whether an element of one of these tags is open: mostly none is, and the stack is not looked through.
    bool any_open(const ImpliedRule& r) const noexcept {
        for (std::size_t k = 0; k < r.key_count; ++k)
            if (open_by_key_[r.keys[k]] > 0) return true;
        return false;
    }

    void end_implied(const ImpliedRule& r, std::size_t base_frames) {
        std::size_t n = frames_.size();
        std::size_t last = std::max(base_frames, n > max_implied_scan ? n - max_implied_scan : 0);
        for (std::size_t j = n; j-- > last;) {
            Frame& frame = frames_[j];
            if (frame.closed || frame.key < 0) continue;
            if (r.targets[frame.key]) {
                for (std::size_t k = n; k-- > j;) {
                    Frame& inner = frames_[k];
                    if (inner.closed) continue;
                    inner.closed = true;
                    if (inner.key >= 0) --open_by_key_[inner.key];
                    if (inner.key == Tag::TABLE.index()) --open_tables_;
                    end_tag(inner.name);
                }
                return;
            }
            if (r.stops[frame.key]) return;
        }
    }

    long long close(long long pos) {
        Frame frame = frames_.back();
        frames_.pop_back();
        text(pos, frame.inner_end + 1);
        if (!frame.closed) {
            if (frame.key >= 0) --open_by_key_[frame.key];
            if (frame.key == Tag::TABLE.index()) --open_tables_;
            end_tag(frame.name);
        }
        return std::max(pos, frame.end + 1);
    }

    // ----- text -----

    /// src[from..to) as text: what is left of markup in it (end tags, a tag the parser did not record, a tag cut off
    /// at the end) is dropped, character references are decoded, and '&', '<', '>' and U+00A0 are written as
    /// references.
    void text(long long from, long long to) {
        long long size = static_cast<long long>(src_.size());
        if (to > size) to = size;
        if (to <= from) return;

        std::string_view t = src_.substr(static_cast<std::size_t>(from), static_cast<std::size_t>(to - from));
        std::size_t i = 0;
        while (i < t.size()) {
            std::size_t run = i;
            while (run < t.size() && !special.text[static_cast<unsigned char>(t[run])]) ++run;
            out_.append(t.data() + i, run - i);
            i = run;
            if (i >= t.size()) return;

            char c = t[i];
            if (c == '<') {
                if (is_markup_start(t, i)) {
                    std::size_t close = t.find('>', i + 1);
                    if (close == npos) return; // an unfinished tag: the rest is markup
                    i = close + 1;
                    continue;
                }
                out_ += "&lt;";
            } else if (c == '&') {
                std::string_view rest = t.substr(i + 1);
                std::size_t consumed = 0;
                if (!rest.empty() && rest[0] == '#') {
                    char32_t ch;
                    consumed = match_numeric(rest, ch);
                    if (consumed) {
                        std::string bytes;
                        append_utf8(bytes, ch);
                        append_escaped(bytes);
                    }
                } else {
                    std::string_view value;
                    consumed = match_named(rest, false, value);
                    if (consumed) append_escaped(value);
                }
                if (consumed) {
                    i += consumed + 1;
                    continue;
                }
                out_ += "&amp;";
            } else if (c == '>') {
                out_ += "&gt;";
            } else if (c == '\r') {
                // a browser reads CR LF and a lone CR as LF
                if (i + 1 >= t.size() || t[i + 1] != '\n') out_ += '\n';
            } else { // 0xC2
                if (i + 1 < t.size() && static_cast<unsigned char>(t[i + 1]) == 0xA0) {
                    out_ += "&nbsp;";
                    ++i;
                } else {
                    out_ += c;
                }
            }
            ++i;
        }
    }

    /// Decoded text or an attribute value: '&', '<', '>', '"' and U+00A0 as references, NUL as U+FFFD.
    void append_escaped(std::string_view s) {
        std::size_t i = 0;
        while (i < s.size()) {
            std::size_t run = i;
            while (run < s.size() && !special.attribute[static_cast<unsigned char>(s[run])]) ++run;
            out_.append(s.data() + i, run - i);
            i = run;
            if (i >= s.size()) return;
            switch (s[i]) {
            case '&': out_ += "&amp;"; break;
            case '<': out_ += "&lt;"; break;
            case '>': out_ += "&gt;"; break;
            case '"': out_ += "&quot;"; break;
            case '\0': out_ += "\xEF\xBF\xBD"; break;
            default: // 0xC2
                if (i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xA0) {
                    out_ += "&nbsp;";
                    ++i;
                } else {
                    out_ += s[i];
                }
            }
            ++i;
        }
    }

    // ----- tags and attributes -----

    void open_tag(std::string_view name, int key, std::size_t index) {
        out_ += '<';
        out_ += name;

        AttrScanner scanner(d_.at(index));
        ScannedAttr a;
        bool is_link = key == Tag::A.index();
        bool is_image = key == Tag::IMG.index();
        bool has_href = false;

        // Where the name of each attribute written starts in the result, to write each one once: a browser keeps the
        // first of the same name. As in .NET, the first 32 are remembered.
        std::size_t written[32];
        std::size_t written_count = 0;

        while (scanner.next(a)) {
            std::string_view raw_name = scanner.name(a);
            if (!is_attribute_name(raw_name)) continue;
            if (raw_name.size() >= 2 && (raw_name[0] | 0x20) == 'o' && (raw_name[1] | 0x20) == 'n') continue; // events
            if (eq_ignore_ascii_case(raw_name, "srcdoc")) continue;
            if (is_link && !policy_.link_rel.empty() && eq_ignore_ascii_case(raw_name, "rel")) continue;

            std::uint8_t flags = attribute_flags(raw_name);
            bool data = raw_name.size() > 5 && starts_with_ignore_ascii_case(raw_name, "data-");
            if (!(data && policy_.o.allow_data_attributes) && !(flags & allowed_attribute)) continue;

            if (seen(raw_name, written, written_count)) continue;

            bool has_value = a.value_start != npos;
            std::optional<std::string> value;
            CowString plain;
            if (eq_ignore_ascii_case(raw_name, "style")) {
                if (has_value) value = sanitize_style(decode(scanner.value(a), true));
                if (!value || value->empty()) continue;
            } else if (flags & url_attribute) {
                if (!has_value) continue;
                CowString decoded = decode(scanner.value(a), true);
                value = eq_ignore_ascii_case(raw_name, "srcset")
                            ? check_srcset(decoded)
                            : check_url(decoded, is_image && eq_ignore_ascii_case(raw_name, "src"));
                if (!value) continue;
                if (is_link && eq_ignore_ascii_case(raw_name, "href")) has_href = true;
            } else if (has_value) {
                plain = decode(scanner.value(a), true);
            }

            if (written_count < 32) written[written_count++] = out_.size() + 1;
            if (value)
                write_attribute(raw_name, std::string_view(*value));
            else if (has_value)
                write_attribute(raw_name, plain.view());
            else
                write_attribute(raw_name, std::nullopt);
        }

        if (is_link && has_href && !policy_.link_rel.empty()) write_attribute("rel", policy_.link_rel);

        out_ += '>';
    }

    static constexpr std::uint8_t allowed_attribute = 1, url_attribute = 2;

    /// Whether the attribute is in allowed_attributes and in url_attributes; the names of a page are few, each is
    /// looked up in the sets once.
    std::uint8_t attribute_flags(std::string_view name) {
        lower_.clear();
        for (char c : name) lower_ += to_lower_ascii(c);
        auto it = attribute_flags_.find(lower_);
        if (it != attribute_flags_.end()) return it->second;
        std::uint8_t flags = static_cast<std::uint8_t>((policy_.o.allowed_attributes.contains(name) ? allowed_attribute : 0) |
                                                       (policy_.o.url_attributes.contains(name) ? url_attribute : 0));
        attribute_flags_.emplace(lower_, flags);
        return flags;
    }

    /// Whether an attribute of this name is already written in this tag (names are written in lower case).
    bool seen(std::string_view name, const std::size_t* written, std::size_t count) const noexcept {
        for (std::size_t k = 0; k < count; ++k) {
            std::size_t p = written[k];
            if (p + name.size() > out_.size()) continue;
            if (eq_ignore_ascii_case(std::string_view(out_).substr(p, name.size()), name) &&
                (p + name.size() == out_.size() || out_[p + name.size()] == '=' || out_[p + name.size()] == ' '))
                return true;
        }
        return false;
    }

    void write_attribute(std::string_view name, std::optional<std::string_view> value) {
        out_ += ' ';
        for (char c : name) out_ += to_lower_ascii(c);
        if (!value) return;
        out_ += "=\"";
        append_escaped(*value);
        out_ += '"';
    }

    // ----- URLs -----

    /// The URL to write, or none to leave the attribute out: a URL with a scheme must have an allowed one; a relative
    /// URL is kept, made absolute when the options ask for it and the page has an address.
    std::optional<std::string> check_url(std::string_view decoded, bool image_source) const {
        // As a browser reads a URL: no leading and trailing C0 controls and spaces, no tabs and line breaks anywhere.
        std::string_view url = trim_controls(decoded);
        std::string value;
        value.reserve(url.size());
        for (char c : url)
            if (c != '\t' && c != '\n' && c != '\r') value += c;

        if (value.empty()) return value;

        std::size_t colon;
        switch (scheme_of(value, colon)) {
        case SchemeKind::invalid:
            return std::nullopt;
        case SchemeKind::present: {
            std::string_view scheme = std::string_view(value).substr(0, colon);
            if (policy_.o.allowed_schemes.contains(scheme)) return value;
            if (image_source && policy_.o.allow_data_images && eq_ignore_ascii_case(scheme, "data") &&
                is_data_image(value))
                return value;
            return std::nullopt;
        }
        default:
            return policy_.o.absolute_urls ? absolute(std::move(value)) : value;
        }
    }

    std::string absolute(std::string relative) const {
        if (!d_.base) return relative;
        // Most links of a page are plain paths ("/catalogue/page-2.html", "item.html?id=5"): resolved, they are the
        // address of the site or of the folder of the page followed by the link as it is written.
        if (is_plain_path(relative)) {
            if (!prefixes_read_) read_prefixes();
            const std::optional<std::string>& prefix = relative[0] == '/' ? site_ : folder_;
            if (prefix) return prefix_allowed_ ? *prefix + relative : relative;
        }
        std::optional<std::string> combined = resolve_relative(relative, *d_.base);
        if (!combined) return relative;
        // made from the page's own address, so its scheme is the page's: still checked, as every other one is
        return scheme_allowed(*combined) ? std::move(*combined) : relative;
    }

    bool scheme_allowed(std::string_view url) const {
        std::size_t colon;
        return !url.empty() && scheme_of(url, colon) == SchemeKind::present &&
               policy_.o.allowed_schemes.contains(url.substr(0, colon));
    }

    void read_prefixes() const {
        prefixes_read_ = true;
        page_prefixes(*d_.base, site_, folder_);
        // both have the page's scheme
        prefix_allowed_ = scheme_allowed(site_ ? *site_ : folder_ ? *folder_ : std::string());
    }

    /// The candidates of a srcset with an allowed URL, joined with ", "; none when none is left.
    std::optional<std::string> check_srcset(std::string_view s) const {
        std::string result;
        bool any = false;
        std::size_t i = 0;
        auto space_or = [&](std::size_t at, bool comma, std::size_t& size) {
            bool space;
            Utf8Char ch = space_at(s, at, space);
            size = ch.size;
            return space || (comma && s[at] == ',');
        };
        while (i < s.size()) {
            std::size_t n;
            while (i < s.size() && space_or(i, true, n)) i += n;
            if (i >= s.size()) break;

            std::size_t url_start = i;
            while (i < s.size() && !space_or(i, false, n)) i += n;
            std::string_view url = s.substr(url_start, i - url_start);
            std::string_view descriptor;
            if (!url.empty() && url.back() == ',') {
                while (!url.empty() && url.back() == ',') url.remove_suffix(1);
            } else {
                std::size_t descriptor_start = i;
                while (i < s.size() && s[i] != ',') ++i;
                descriptor = trim(s.substr(descriptor_start, i - descriptor_start));
            }

            if (url.empty()) continue;
            // a data: URL holds commas: its candidate cannot be split from the next one safely
            if (starts_with_ignore_ascii_case(url, "data:")) break;

            std::optional<std::string> checked = check_url(url, false);
            if (checked && !checked->empty()) {
                if (any) result += ", ";
                result += *checked;
                if (!descriptor.empty()) {
                    result += ' ';
                    result += descriptor;
                }
                any = true;
            }
        }
        if (!any) return std::nullopt;
        return result;
    }

    // ----- CSS -----

    /// The declarations of a style attribute with an allowed property and a plain value, as "name: value; ...". A
    /// value is plain when it has no backslash (no CSS escapes), no comment, no '<', no ';' in quotes, its quotes are
    /// paired, and it calls no function that loads or runs something (url, image, expression, ...).
    std::optional<std::string> sanitize_style(std::string_view css) const {
        if (css.empty()) return std::nullopt;
        std::optional<std::string> result;
        std::size_t start = 0;
        for (;;) {
            std::size_t semicolon = css.find(';', start);
            std::string_view declaration =
                css.substr(start, semicolon == npos ? npos : semicolon - start);
            std::size_t colon = declaration.find(':');
            if (colon != npos && colon > 0) {
                std::string_view name = trim(declaration.substr(0, colon));
                std::string_view value = trim(declaration.substr(colon + 1));
                if (!name.empty() && !value.empty() && is_css_name(name) &&
                    policy_.o.allowed_css_properties.contains(name) && is_plain_css_value(value)) {
                    if (result)
                        *result += "; ";
                    else
                        result.emplace();
                    for (char c : name) *result += to_lower_ascii(c);
                    *result += ": ";
                    *result += value;
                }
            }
            if (semicolon == npos) break;
            start = semicolon + 1;
        }
        return result;
    }
};

const SanitizeOptions& default_options() {
    static const SanitizeOptions options;
    return options;
}

std::string sanitize_document(const DocumentData& d, const SanitizeOptions& options);

/// A page that starts with "<?xml" is parsed as XML, without the rules by which HTML closes tags (a <p> before a
/// <div>). A browser reads the result as HTML, and there "<?xml ...>" is a comment: so is "<!xml ...>", which keeps
/// the parser in HTML.
std::optional<std::string> sanitize_as_html(const DocumentData& d, const SanitizeOptions& options) {
    std::string_view s = d.source;
    std::size_t start = 0;
    while (start < s.size()) {
        bool space;
        Utf8Char ch = space_at(s, start, space);
        if (!space && ch.c != 0xFEFF) break;
        start += ch.size;
    }
    if (!starts_with_ignore_ascii_case(s.substr(start), "<?xml")) return std::nullopt;
    std::string html;
    html.reserve(s.size());
    html.append(s.substr(0, start + 1));
    html += '!';
    html.append(s.substr(start + 2));
    Document as_html = Document::parse(html, d.url);
    return sanitize_document(*as_html.data(), options);
}

std::string sanitize_document(const DocumentData& d, const SanitizeOptions& options) {
    if (std::optional<std::string> as_html = sanitize_as_html(d, options)) return std::move(*as_html);
    Policy policy(options);
    Writer w(d, policy, d.source.size());
    w.write(0, 0, static_cast<long long>(INT_MAX));
    return w.take();
}

} // namespace
} // namespace detail

std::string Node::sanitize() const { return sanitize(detail::default_options()); }

std::string Node::sanitize(const SanitizeOptions& options) const {
    const detail::NodeData& n = detail::data(*this);
    detail::Policy policy(options);
    detail::Writer w(detail::doc(*this), policy, static_cast<std::size_t>(n.end - n.start + 1));
    w.write(index(), n.start, n.end);
    return w.take();
}

std::string Document::sanitize() const { return sanitize(detail::default_options()); }

std::string Document::sanitize(const SanitizeOptions& options) const { return detail::sanitize_document(*d_, options); }

std::string sanitize_html(std::string_view html) { return sanitize_html(html, detail::default_options()); }

std::string sanitize_html(std::string_view html, const SanitizeOptions& options) {
    if (html.empty()) return {};
    return Document::parse_view(html).sanitize(options);
}

} // namespace fasthtmlparser
