// HTML → Markdown (CommonMark with the GitHub tables, strikethrough and task lists) in one pass over the tag list:
// a port of z3l.FastHtmlParser's MarkdownConverter, with the same output byte for byte.
//
// The tags are read as the parser recorded them, in document order; the text is what the source has between them.
// Elements that end with something (a block, a list item, "**") are kept on a stack of frames, by their position in
// the source; all others (span, font, custom tags) need nothing: their end tags are skipped as markup in the text.
// What is written before a piece of content (a line break, a blank line, the indent of a list, its marker, "**") is
// only noted and written when the content comes, so empty elements give nothing and no line ends with a space.
// The time and the size of the result grow linearly with the page on any markup.
//
// .NET reads the page as UTF-16 code units, and the rules of Markdown look at the chars next to a marker: here a
// char above U+FFFF is read as .NET reads its surrogates (see unit_at and unit_before), and where a length counts
// (the padding budget of the tables) it is counted in UTF-16 code units.

#include <algorithm>
#include <array>
#include <climits>
#include <initializer_list>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "chars.hpp"
#include "document_data.hpp"
#include "fasthtmlparser/document.hpp"
#include "fasthtmlparser/tag.hpp"

namespace fasthtmlparser {

namespace detail {
namespace {

// ----- what a tag is in Markdown -----

enum class Md : std::uint8_t {
    Inline,  // span, font, label, custom tags, ...: only its content counts
    Skip,    // script, style, head, svg, select, ...: nothing of it is text of the page
    Block,   // div, p, section, ...: a paragraph of its own
    Heading, // h1-h6

    // inline pairs, in this order (see Converter::bit)
    Strong,
    Em,
    Del,
    Sub,
    Sup,
    Quote,
    Link,

    Image,
    Code, // code, kbd, samp, tt
    Pre,  // pre, listing, xmp, plaintext
    Br,
    Hr,
    List, // ul, menu, dir
    OrderedList,
    ListItem,
    Blockquote,
    Term,       // dt
    Definition, // dd
    Table,
    TableRow,
    TableCell, // td, th
    TablePart, // thead, tbody, tfoot
    Caption,
    Input,
};

const std::array<Md, tag_count>& kinds() {
    static const std::array<Md, tag_count> table = [] {
        std::array<Md, tag_count> k{}; // Inline
        auto set = [&k](Md kind, std::initializer_list<Tag> tags) {
            for (Tag t : tags) k[t.index()] = kind;
        };
        set(Md::Skip,
            {// not shown by a browser
             Tag::HEAD, Tag::TITLE, Tag::SCRIPT, Tag::STYLE, Tag::NOSCRIPT, Tag::TEMPLATE, Tag::NOFRAMES, Tag::NOEMBED,
             Tag::COMMENT, Tag::DOCTYPE, Tag::XML_DECLARATION, Tag::META, Tag::LINK, Tag::BASE, Tag::BASEFONT,
             Tag::BGSOUND, Tag::PARAM, Tag::SOURCE, Tag::TRACK, Tag::COL, Tag::COLGROUP, Tag::DATALIST, Tag::WBR,
             Tag::AREA, Tag::MAP, Tag::FRAME, Tag::FRAMESET, Tag::NEXTID, Tag::SPACER,
             // shown, but not as text: pictures, players, form controls
             Tag::SVG, Tag::CANVAS, Tag::IFRAME, Tag::EMBED, Tag::OBJECT, Tag::APPLET, Tag::AUDIO, Tag::VIDEO,
             Tag::SELECT, Tag::OPTION, Tag::OPTGROUP, Tag::TEXTAREA, Tag::KEYGEN, Tag::ISINDEX, Tag::PROGRESS,
             Tag::METER});
        set(Md::Block, {Tag::HTML,    Tag::BODY,   Tag::P,      Tag::DIV,        Tag::SECTION, Tag::ARTICLE,
                        Tag::ASIDE,   Tag::NAV,    Tag::HEADER, Tag::FOOTER,     Tag::MAIN,    Tag::ADDRESS,
                        Tag::FIGURE,  Tag::FIGCAPTION, Tag::FORM, Tag::FIELDSET, Tag::LEGEND,  Tag::DETAILS,
                        Tag::SUMMARY, Tag::DIALOG, Tag::DL,     Tag::HGROUP,     Tag::SEARCH,  Tag::CENTER,
                        Tag::MARQUEE, Tag::MULTICOL});
        set(Md::Heading, {Tag::H1, Tag::H2, Tag::H3, Tag::H4, Tag::H5, Tag::H6});
        set(Md::Strong, {Tag::STRONG, Tag::B});
        set(Md::Em, {Tag::EM, Tag::I, Tag::CITE, Tag::DFN, Tag::VAR});
        set(Md::Del, {Tag::DEL, Tag::S, Tag::STRIKE});
        set(Md::Sub, {Tag::SUB});
        set(Md::Sup, {Tag::SUP});
        set(Md::Quote, {Tag::Q});
        set(Md::Link, {Tag::A});
        set(Md::Image, {Tag::IMG});
        set(Md::Code, {Tag::CODE, Tag::KBD, Tag::SAMP, Tag::TT});
        set(Md::Pre, {Tag::PRE, Tag::LISTING, Tag::XMP, Tag::PLAINTEXT});
        set(Md::Br, {Tag::BR});
        set(Md::Hr, {Tag::HR});
        set(Md::List, {Tag::UL, Tag::MENU, Tag::DIR});
        set(Md::OrderedList, {Tag::OL});
        set(Md::ListItem, {Tag::LI});
        set(Md::Blockquote, {Tag::BLOCKQUOTE});
        set(Md::Term, {Tag::DT});
        set(Md::Definition, {Tag::DD});
        set(Md::Table, {Tag::TABLE});
        set(Md::TableRow, {Tag::TR});
        set(Md::TableCell, {Tag::TD, Tag::TH});
        set(Md::TablePart, {Tag::THEAD, Tag::TBODY, Tag::TFOOT});
        set(Md::Caption, {Tag::CAPTION});
        set(Md::Input, {Tag::INPUT});
        return k;
    }();
    return table;
}

// ----- chars as .NET reads them -----

inline bool is_surrogate(char32_t c) noexcept { return c >= 0xD800 && c <= 0xDFFF; }

/// The UTF-16 code unit .NET reads at s[i]: the char, or for a char above U+FFFF its high surrogate; 0 past the end.
inline char32_t unit_at(std::string_view s, std::size_t i) noexcept {
    if (i >= s.size()) return 0;
    unsigned char b = static_cast<unsigned char>(s[i]);
    if (b < 0x80) return b;
    char32_t c = decode_utf8(s, i).c;
    return c > 0xFFFF ? 0xD800 : c;
}

/// The UTF-16 code unit .NET reads right before s[i] (i > 0): for a char above U+FFFF its low surrogate.
inline char32_t unit_before(std::string_view s, std::size_t i) noexcept {
    unsigned char b = static_cast<unsigned char>(s[i - 1]);
    if (b < 0x80) return b;
    char32_t c = decode_utf8_before(s, i).c;
    return c > 0xFFFF ? 0xDC00 : c;
}

/// .NET: c <= ' ' || char.IsWhiteSpace(c).
inline bool is_space_char(char32_t c) noexcept { return c <= ' ' || is_whitespace(c); }

/// A punctuation char for the rules of emphasis: Unicode punctuation and symbols (an emoji is one, as its surrogates).
inline bool is_punctuation(char32_t c) noexcept { return is_punctuation_or_symbol(c) || is_surrogate(c); }

/// Whether s[i..] starts with whitespace (.NET IsSpace, of the char there).
inline bool space_at_pos(std::string_view s, std::size_t i) noexcept { return is_space_char(unit_at(s, i)); }

/// .NET's TrimStart: char.IsWhiteSpace from the start.
std::string_view trim_start(std::string_view s) noexcept {
    std::size_t i = 0;
    while (i < s.size()) {
        bool space;
        Utf8Char ch = space_at(s, i, space);
        if (!space) break;
        i += ch.size;
    }
    return s.substr(i);
}

/// Decodes the character reference after '&' (rest is the text right after it) onto out; returns the bytes consumed,
/// 0 when it is not a reference.
std::size_t decode_reference(std::string_view rest, std::string& out) {
    if (!rest.empty() && rest[0] == '#') {
        char32_t c;
        std::size_t n = match_numeric(rest, c);
        if (n) append_utf8(out, c);
        return n;
    }
    std::string_view value;
    std::size_t n = match_named(rest, false, value);
    if (n) out.append(value);
    return n;
}

constexpr std::string_view empty_comment = "<!---->"; // punctuation for the rules of emphasis, and not shown

// What separates the next content from what is written, in rising order.
constexpr int none = 0;
constexpr int hard = 1;  // <br>: a line break inside a paragraph
constexpr int line = 2;  // the next line: a list item, a table row
constexpr int blank = 3; // a blank line: the next block

// Deeper lists and quotes are not indented any more: every line of a page starts with at most this much.
constexpr int max_prefix_depth = 32;
constexpr int max_prefix_width = 64;

constexpr int marker_bullet = 1;
constexpr int marker_definition = 2;
constexpr int marker_number = 3; // + the number

constexpr int max_list_number = 999'999'999; // CommonMark: at most nine digits

int digits(int number) {
    int n = 1;
    while (number >= 10) {
        number /= 10;
        ++n;
    }
    return n;
}

std::size_t longest_run(std::string_view text, char c) {
    std::size_t longest = 0;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] != c) {
            ++i;
            continue;
        }
        std::size_t run = 1;
        while (i + run < text.size() && text[i + run] == c) ++run;
        longest = std::max(longest, run);
        i += run;
    }
    return longest;
}

bool is_language_char(unsigned char c) {
    return is_alnum(c) || c == '+' || c == '-' || c == '#' || c == '.' || c == '_';
}

/// The language of class="language-x" or "lang-x", or "".
std::string_view language_of(std::string_view classes) {
    while (!classes.empty()) {
        classes = trim_start(classes);
        std::size_t end = 0;
        while (end < classes.size()) {
            bool space;
            Utf8Char ch = space_at(classes, end, space);
            if (space) break;
            end += ch.size;
        }
        std::string_view name = classes.substr(0, end);
        classes = classes.substr(end);

        std::size_t prefix = starts_with_ignore_ascii_case(name, "language-") ? 9
                             : starts_with_ignore_ascii_case(name, "lang-")   ? 5
                                                                              : 0;
        if (prefix == 0 || name.size() == prefix || name.size() > prefix + 32) continue;
        name = name.substr(prefix);
        if (!std::all_of(name.begin(), name.end(), [](char c) { return is_language_char(static_cast<unsigned char>(c)); }))
            continue;
        return name;
    }
    return {};
}

/// A link that is made absolute by putting it after the address of the site or of the folder of the page: a path of
/// plain chars with nothing to resolve in it (no "." or ".." names, no "//", no percent-escapes), that starts with
/// "/" or with a name.
bool is_plain_path(std::string_view link) {
    unsigned char first = static_cast<unsigned char>(link[0]);
    if (first == '/' ? link.size() > 1 && link[1] == '/' : !is_alnum(first)) return false;
    // one pass: only plain chars, and no "/.", "./", "//", ".?" or ".#" (a name that is or ends with a dot, an empty
    // name)
    unsigned char previous = 0;
    for (char ch : link) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (!is_alnum(c)) {
            switch (c) {
            case '-': case '_': case '~': case '=': case '&': case '+': case ',': case ';':
                break;
            case '.':
                if (previous == '/') return false;
                break;
            case '/':
                if (previous == '.' || previous == '/') return false;
                break;
            case '?': case '#':
                if (previous == '.') return false;
                break;
            default:
                return false;
            }
        }
        previous = c;
    }
    // an empty query or fragment, a name that ends with a dot
    return previous != '.' && previous != '?' && previous != '#';
}

/// An address worth writing: not a script and not a file packed into the page.
bool is_usable_url(std::string_view url) {
    if (url.empty()) return false;
    // every scheme left out has a ':' among its first chars
    std::size_t colon = url.substr(0, 12).find(':');
    if (colon == npos) return true;
    std::string_view scheme = url.substr(0, colon);
    return !eq_ignore_ascii_case(scheme, "javascript") && !eq_ignore_ascii_case(scheme, "vbscript") &&
           !eq_ignore_ascii_case(scheme, "data");
}

/// How many "(" are open after url; -1 when a ")" has none.
int count_parentheses(std::string_view url, int open) {
    for (char c : url) {
        if (c == '(')
            ++open;
        else if (c == ')' && --open < 0)
            return -1;
    }
    return open;
}

/// Whether the text from i on has only what a rule ("---"), a heading underline ("===") or the second line of a
/// table ("--- | ---") is made of.
bool is_rule_line(std::string_view text, std::size_t i) {
    for (; i < text.size(); ++i) {
        char c = text[i];
        if (c != '-' && c != '=' && c != '_' && c != '*' && c != '|' && c != ':' && c != ' ' && c != '\t') return false;
    }
    return true;
}

/// Whether the '[' at i starts "[ ]" or "[x]".
bool is_task_box(std::string_view text, std::size_t i) {
    std::size_t end = i + 1;
    if (end < text.size() && (text[end] == 'x' || text[end] == 'X')) {
        ++end;
    } else {
        while (end < text.size() && space_at_pos(text, end)) {
            unsigned char b = static_cast<unsigned char>(text[end]);
            end += b < 0x80 ? 1 : decode_utf8(text, end).size; // written as one space
        }
        if (end == i + 1) return false;
    }
    return end < text.size() && text[end] == ']';
}

/// Whether the '&' at i starts what looks like a character reference: "&copy;", "&#169;".
bool is_reference(std::string_view text, std::size_t i) {
    std::size_t start = i + 1;
    if (start < text.size() && text[start] == '#') ++start;
    std::size_t end = start;
    while (end < text.size() && end - start < 32 && is_alnum(static_cast<unsigned char>(text[end]))) ++end;
    return end > start && end < text.size() && text[end] == ';';
}

/// Whether the tag at i is a <br>.
bool is_line_break_tag(std::string_view text, std::size_t i) {
    if (i + 3 >= text.size()) return false;
    if ((text[i + 1] | 0x20) != 'b' || (text[i + 2] | 0x20) != 'r') return false;
    char c = text[i + 3];
    return c == '>' || c == '/' || is_whitespace(unit_at(text, i + 3));
}

// The chars that may need a backslash wherever they stand. '#', '-', '+', '>', '=' and digits only start something
// at the start of a block: see block_start.
constexpr bool is_special(unsigned char c) {
    switch (c) {
    case '\\': case '`': case '*': case '_': case '[': case ']': case '<': case '&': case '|': case '~': return true;
    default: return false;
    }
}

// ----- the converter -----

struct Frame {
    int end;       // the last char of the element
    int inner_end; // the last char of its content
    Md kind;
    int a, b, c; // what its kind needs: a list its next number (-1: bullets), the list around it, its marker
};

struct Prefix {
    int width = 0;  // of a list item: its indent; 0: a quote, "> "
    int marker = 0; // the marker that takes the place of the indent on the first line; 0 when it is written
    bool other = false; // "*" and "1)" in place of "-" and "1.": the list comes right after another one of its kind
};

struct Wrapper {
    Md kind = Md::Inline;
    bool opened = false; // its start is written
};

struct TableState {
    int end = 0;     // the last char of the table
    int columns = 0; // of its widest row
    int rows = 0;    // rows written
    int column = 0;  // in the open row: where the next cell goes
    int row_end = 0; // the last char of the open row
    bool row_open = false;
    bool header_row = false; // the first row is the heading row
    bool spans = false;      // a cell has a colspan or a rowspan
};

struct TableScan {
    int rows = 0, columns = 0, cells = 0;
    int column = 0, row_end = 0, row_cells = 0;
    bool row_open = false, row_in_head = false, row_all_headings = false;
    bool header_row = false, blocks = false, spans = false;
};

class Converter {
public:
    Converter(const DocumentData& d, const MarkdownOptions& options, long long length)
        : d_(d), src_(d.source), links_(options.links), images_(options.images),
          pad_budget_(4LL * length + 4096) {
        frames_.reserve(32);
    }

    std::string run(int first, int root, int start, int end) {
        out_.reserve(static_cast<std::size_t>(std::max(256, (end - start + 1) / 2)));
        const int count = static_cast<int>(d_.size());
        int pos = start; // the source is written up to here

        for (int i = first; i < count; ++i) {
            const NodeData& node = d_.node(static_cast<std::size_t>(i));
            int tag_start = node.start;
            if (tag_start > end) break;

            while (!frames_.empty() && frames_.back().end < tag_start) pos = close_frame(pos);
            text(pos, tag_start);

            // a tag without an end (<br>, <img>, a comment) has no content
            bool container = node.inner_start > 0 && node.inner_end > 0;
            pos = container ? node.inner_start : node.end + 1;

            int key = node.key;
            if (key < 0) continue; // a custom tag: only its content counts

            Md kind = kinds()[static_cast<std::size_t>(key)];
            if (kind == Md::Inline) continue;

            if (in_table_ && table_.row_open && cell_depth_ == 0 && tag_start > table_.row_end) end_row();

            if (open_tag(i, node, kind, container, i == root)) {
                // written as a whole, or left out: the tags inside it are passed over
                int node_end = node.end;
                pos = node_end + 1;
                while (i + 1 < count && d_.node(static_cast<std::size_t>(i + 1)).start <= node_end) ++i;
            }
        }

        while (!frames_.empty()) pos = close_frame(pos);
        text(pos, end + 1);
        return std::move(out_);
    }

private:
    // the page
    const DocumentData& d_;
    std::string_view src_;
    bool links_, images_;
    bool page_read_ = false;
    bool has_site_ = false, has_folder_ = false;
    std::string page_site_;   // "https://example.com": what a link that starts with "/" is put after
    std::string page_folder_; // "https://example.com/dir/": the same for a link that starts with a name

    // the result, and text taken out of markup on its way there
    std::string out_;
    std::string scratch_;
    std::string decoded_;

    // the open elements
    std::vector<Frame> frames_;
    int list_frame_ = -1;              // the innermost open list, or -1
    std::ptrdiff_t last_list_end_ = -1; // the length of the result when the last list ended
    int last_list_depth_ = 0;          // the prefixes around that list
    bool last_list_ordered_ = false;
    bool last_list_other_ = false; // it had the other marker

    // what is written before the next content
    int break_ = none;
    int break_depth_ = INT_MAX; // how many of the prefixes the blank line keeps
    bool pending_space_ = false; // whitespace seen: one space before the next text
    bool line_empty_ = true;     // nothing is written on the line (in the table cell) yet: no space goes there
    bool block_start_ = true;    // the next char is where Markdown looks for "#", "-", "1." and the like
    int heading_pending_ = 0;    // the level of a heading whose "## " is not written yet
    std::ptrdiff_t heading_start_ = 0; // where the text of the heading starts in the result
    bool in_heading_ = false;

    // the prefixes of the lines: lists and quotes
    std::array<Prefix, max_prefix_depth> prefixes_{};
    int prefix_count_ = 0;
    int prefix_width_ = 0;     // the chars they put before every line
    int marker_pending_ = 0;   // markers not written yet
    int cell_prefix_base_ = 0; // the prefixes from here on are of lists inside the open table cell

    // The open inline pairs, outermost first. A pair starts with the first content inside it and ends with its
    // element, or before a block ends (then it starts again with the next content).
    std::array<Wrapper, 8> wraps_{};
    int wrap_count_ = 0;
    int wraps_opened_ = 0;
    int wraps_to_open_ = 0;
    int active_ = 0; // a bit per kind: <b><b>x</b></b> is one pair
    Md last_close_ = Md::Inline; // the "**", "*" or "~~" written last, to join it with the same one starting right after
    std::ptrdiff_t last_close_position_ = 0;
    int link_depth_ = 0;            // inside the text of a link or of an image: brackets are escaped
    std::ptrdiff_t bracket_ = -2;   // where the last plain ']' is in the result
    int close_risk_ = 0;            // 1: the "**", "*" or "~~" written last comes after a punctuation char
    std::ptrdiff_t close_position_ = 0; // where that marker ends in the result
    char close_marker_ = 0;         // its char
    std::string_view link_url_;     // of the open link: a view of the source or of link_storage_
    std::string link_storage_;
    std::string image_storage_;     // the address of an image, when it is not a view of the source
    const std::string* link_prefix_ = nullptr; // what its address is put after, see resolve_url
    int title_start_ = 0, title_length_ = 0;  // its title in the source

    // One table at a time: a table with a table inside is not written as a table.
    TableState table_;
    bool in_table_ = false;
    bool gap_ = false;    // in a table, outside its cells: nothing there is text of the table
    int cell_depth_ = 0;  // 1 inside a cell
    std::vector<int> covered_; // per column, the rows below the current one that a cell with a rowspan covers
    int covered_count_ = 0;

    // The cells that may still be written without content, to make the rows of a table even.
    long long pad_budget_;

    std::ptrdiff_t len() const noexcept { return static_cast<std::ptrdiff_t>(out_.size()); }

    // ----- the open elements -----

    void push(const NodeData& node, Md kind, int a = 0, int b = 0, int c = 0) {
        frames_.push_back(Frame{node.end, node.inner_end, kind, a, b, c});
    }

    /// Returns true when the element is done with: its content is not to be read as tags and text.
    bool open_tag(int index, const NodeData& node, Md kind, bool container, bool is_root) {
        if (gap_) {
            // Between the cells of a table only the parts of the table count, and what is wrapped around them.
            switch (kind) {
            case Md::Table: case Md::TableRow: case Md::TableCell: case Md::TablePart: case Md::Caption:
            case Md::Strong: case Md::Em: case Md::Del: case Md::Sub: case Md::Sup: case Md::Quote: case Md::Link:
                break;
            case Md::Skip: case Md::Code: case Md::Pre:
                return true;
            default:
                return false;
            }
        }

        switch (kind) {
        case Md::Skip:
            return !is_root; // asked for directly (title.markdown()), it still gives its text

        case Md::Block:
            set_break(blank);
            if (container) push(node, Md::Block);
            return false;

        case Md::Heading:
            set_break(blank);
            if (!container) return false;
            if (in_heading_ || cell_depth_ > 0) {
                push(node, Md::Block);
                return false;
            }
            in_heading_ = true;
            heading_pending_ = node.key - static_cast<int>(Tag::H1.index()) + 1;
            push(node, Md::Heading);
            return false;

        case Md::Strong: case Md::Em: case Md::Del: case Md::Sub: case Md::Sup: case Md::Quote:
            if (container && activate(kind)) push(node, kind);
            return false;

        case Md::Link:
            // a link inside a link is its text
            if (container && links_ && (active_ & bit(Md::Link)) == 0 && read_link(index) && activate(Md::Link))
                push(node, Md::Link);
            return false;

        case Md::Image:
            if (images_) write_image(index);
            return false;

        case Md::Code:
            if (!container) return false;
            write_code(node);
            return true;

        case Md::Pre:
            if (!container) return false;
            if (in_heading_ || cell_depth_ > 0) {
                // one line there: a code span, set apart as a block is
                set_break(blank);
                write_code(node);
                set_break(blank);
            } else {
                write_pre(index, node);
            }
            return true;

        case Md::Br:
            set_break(hard);
            return false;

        case Md::Hr:
            set_break(blank);
            if (in_heading_ || cell_depth_ > 0) return false; // no rule in one line
            start_line();
            out_ += "---";
            line_empty_ = false;
            block_start_ = false;
            set_break(blank);
            return false;

        case Md::List: case Md::OrderedList: {
            // a list in a list item follows its text on the next line; any other list is a block of its own
            set_break(prefix_count_ > 0 && prefixes_[prefix_count_ - 1].width != 0 ? line : blank);
            if (!container) return false;

            // Two lists of one kind with nothing between them would be read as one list: the second one gets the
            // other marker ("*" for "-", "1)" for "1.").
            bool ordered = kind == Md::OrderedList;
            bool other = last_list_end_ == len() && last_list_ordered_ == ordered &&
                         last_list_depth_ == prefix_count_ && !last_list_other_;
            push(node, Md::List, ordered ? read_start(index) : -1, list_frame_, other ? 1 : 0);
            list_frame_ = static_cast<int>(frames_.size()) - 1;
            return false;
        }

        case Md::ListItem: {
            set_break(line);
            last_list_end_ = -1;
            if (!container) return false;

            int marker = marker_bullet, width = 2;
            bool other = false;
            if (list_frame_ >= 0) {
                Frame& list = frames_[static_cast<std::size_t>(list_frame_)];
                other = list.c != 0;
                if (list.a >= 0) {
                    marker = marker_number + list.a;
                    width = digits(list.a) + 2;
                    if (list.a < max_list_number) ++list.a;
                }
            }
            if (!can_indent(width)) {
                push(node, Md::ListItem);
                return false;
            }
            push_prefix(width, marker, other);
            push(node, Md::ListItem, 1);
            return false;
        }

        case Md::Blockquote:
            set_break(blank);
            if (!container) return false;
            if (!can_indent(2) || in_heading_ || cell_depth_ > 0) {
                push(node, Md::Block);
                return false;
            }
            push_prefix(0, 0, false);
            push(node, Md::Blockquote);
            return false;

        case Md::Term:
            set_break(blank);
            if (container) push(node, Md::Term);
            return false;

        case Md::Definition:
            set_break(line);
            if (!container) return false;
            if (!can_indent(2)) {
                push(node, Md::ListItem);
                return false;
            }
            push_prefix(2, marker_definition, false);
            push(node, Md::ListItem, 1);
            return false;

        case Md::Input:
            write_checkbox(index);
            return false;

        case Md::Table:
            open_table(index, node, container);
            return false;

        case Md::TableRow:
            open_row(node, container);
            return false;

        case Md::TableCell:
            open_cell(index, node, container);
            return false;

        case Md::Caption:
            return open_caption(node, container);

        default: // thead, tbody, tfoot
            return false;
        }
    }

    /// Ends the innermost open element; returns the position after it.
    int close_frame(int pos) {
        Frame frame = frames_.back();
        frames_.pop_back();
        text(pos, frame.inner_end + 1);

        switch (frame.kind) {
        case Md::Block:
            set_break(blank);
            break;

        case Md::Heading: {
            bool written = heading_pending_ == 0;
            in_heading_ = false;
            heading_pending_ = 0;
            pending_space_ = false;
            set_break(blank);
            if (written) escape_heading_end();
            break;
        }

        case Md::Strong: case Md::Em: case Md::Del: case Md::Sub: case Md::Sup: case Md::Quote: case Md::Link:
            deactivate(frame.kind);
            break;

        case Md::List:
            list_frame_ = frame.b;
            last_list_end_ = len();
            last_list_ordered_ = frame.a >= 0;
            last_list_other_ = frame.c != 0;
            last_list_depth_ = prefix_count_;
            set_break(blank);
            break;

        case Md::ListItem:
            // A blank line asked for at the end of an item (</p></li>, </ul></li>) is not one between the items.
            if (frame.a != 0 && pop_prefix() && break_ > line) break_ = line;
            last_list_end_ = -1; // a list in the next item is not a neighbour of the one that ended in this item
            set_break(line);
            break;

        case Md::Blockquote:
            pop_prefix();
            set_break(blank);
            break;

        case Md::Term:
            set_break(line);
            break;

        case Md::Table:
            close_table();
            break;

        case Md::TableCell:
            close_cell(frame.a, frame.b);
            break;

        case Md::Caption:
            set_break(blank);
            gap_ = true;
            break;

        default:
            break;
        }
        return frame.end + 1;
    }

    // ----- text -----

    /// Writes the source text [from, to): what is between two tags.
    void text(int from, int to) {
        if (to <= from || gap_) return;
        std::string_view t = slice(src_, static_cast<std::size_t>(from), static_cast<std::size_t>(to));
        if (t.find_first_of("<&") != npos) t = clean(t);
        write_text(t);
    }

    /// The text without what is left of the markup in it (end tags, a tag cut off by the next one) and with its
    /// character references decoded.
    std::string_view clean(std::string_view t) {
        scratch_.clear();
        for (std::size_t i = 0; i < t.size(); ++i) {
            char c = t[i];
            if (c == '<') {
                if (is_markup_start(t, i)) {
                    std::size_t close = find_byte(t, '>', i + 1);
                    if (close == npos) break; // an unfinished tag: the rest is markup
                    i = close;
                    continue;
                }
            } else if (c == '&') {
                std::size_t consumed = decode_reference(t.substr(i + 1), scratch_);
                if (consumed > 0) {
                    i += consumed;
                    continue;
                }
            }
            scratch_.push_back(c);
        }
        return scratch_;
    }

    /// The text of source[from, to) in scratch_: tags, comments and invisible content removed, character references
    /// decoded. Whitespace is collapsed and trimmed, or with preserve kept as written (line breaks as LF, <br> as a
    /// line break). raw: the content is text only, nothing in it is a tag or a character reference.
    std::string_view collect_text(int from, int to, bool preserve, bool raw = false) {
        scratch_.clear();
        if (to <= from) return {};
        std::string_view t = slice(src_, static_cast<std::size_t>(from), static_cast<std::size_t>(to));
        bool space = false;

        for (std::size_t i = 0; i < t.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(t[i]);
            if (c == '<' && !raw && is_markup_start(t, i)) {
                if (preserve && is_line_break_tag(t, i)) scratch_.push_back('\n');
                std::size_t last = skip_markup(t, i);
                if (last == npos) break;
                i = last;
                continue;
            }

            // the char at i, or what the reference there stands for
            std::string_view piece;
            char32_t first;
            if (c == '&' && !raw) {
                decoded_.clear();
                std::size_t consumed = decode_reference(t.substr(i + 1), decoded_);
                if (consumed > 0) {
                    piece = decoded_;
                    first = decode_utf8(decoded_, 0).c;
                    i += consumed;
                }
            }
            if (piece.empty()) {
                if (c < 0x80) {
                    piece = t.substr(i, 1);
                    first = c;
                } else {
                    Utf8Char ch = decode_utf8(t, i);
                    piece = t.substr(i, ch.size);
                    first = ch.c;
                    i += ch.size - 1;
                }
            }

            if (preserve) {
                if (first == '\r') {
                    // CR LF and a lone CR are line breaks, as a browser reads the page
                    if (i + 1 < t.size() && t[i + 1] == '\n') continue;
                    piece = "\n";
                }
                scratch_.append(piece);
            } else if (is_space_char(first)) {
                space = !scratch_.empty(); // a reference to two chars, the first a space, is a space (as in .NET)
            } else {
                if (space) {
                    scratch_.push_back(' ');
                    space = false;
                }
                scratch_.append(piece);
            }
        }
        return scratch_;
    }

    // ----- attributes -----

    Node node_at(int index) const { return d_.at(static_cast<std::size_t>(index)); }

    /// The value of the first attribute with that name as written, or "".
    std::string_view attribute(int index, std::string_view name) const {
        AttrScanner scanner(node_at(index));
        ScannedAttr a;
        while (scanner.next(a)) {
            if (eq_ignore_ascii_case(scanner.name(a), name)) return scanner.value(a);
        }
        return {};
    }

    /// The number an ordered list starts with.
    int read_start(int index) const {
        std::string_view value = trim(attribute(index, "start"));
        if (value.empty() || value.size() > 9) return 1;
        int start = 0;
        for (char c : value) {
            if (!is_digit(static_cast<unsigned char>(c))) return 1;
            start = start * 10 + (c - '0');
        }
        return start;
    }

    // ----- links and images -----

    /// Reads href and title of an <a>; false when it is not a link to write (no address, a script).
    bool read_link(int index) {
        std::string_view href;
        bool has_href = false, has_title = false;
        std::size_t title_start = 0, title_length = 0;

        AttrScanner scanner(node_at(index));
        ScannedAttr a;
        while (scanner.next(a)) {
            std::string_view name = scanner.name(a);
            if (name.size() == 4) {
                if (has_href || !eq_ignore_ascii_case(name, "href")) continue;
                has_href = true;
                if (a.value_start != npos) href = scanner.value(a);
            } else if (name.size() == 5) {
                if (has_title || !eq_ignore_ascii_case(name, "title")) continue;
                has_title = true;
                if (a.value_start != npos) {
                    title_start = a.value_start;
                    title_length = a.value_len;
                }
            }
        }
        if (!has_href) return false;

        const std::string* prefix;
        std::string_view url = resolve_url(href, prefix, link_storage_);
        if (!is_usable_url(url)) return false;

        link_url_ = url;
        link_prefix_ = prefix;
        title_start_ = static_cast<int>(title_start);
        title_length_ = static_cast<int>(title_length);
        return true;
    }

    /// The address as Node::href gives it: character references decoded and, when the page has a URL, made
    /// absolute: prefix, if there is one, followed by what is returned. "" for an empty address and for "#". The
    /// result is a view of the source or of storage.
    std::string_view resolve_url(std::string_view raw, const std::string*& prefix, std::string& storage) {
        prefix = nullptr;
        raw = trim(raw);
        if (raw.empty() || raw == "#") return {};

        bool decode_it = needs_decoding(raw);
        if (!decode_it && (starts_with_ignore_ascii_case(raw, "http://") || starts_with_ignore_ascii_case(raw, "https://")))
            return raw; // already what it would be resolved to

        if (!page_read_) read_page();
        if (!d_.base) {
            if (!decode_it) return raw;
            storage = std::move(decode(raw, true)).str();
            return storage;
        }

        // Most links of a page are plain paths ("/catalogue/page-2.html", "item.html?id=5"): resolved, they are the
        // address of the site or of the folder of the page followed by the link as it is written.
        if (!decode_it && is_plain_path(raw)) {
            if (raw[0] == '/') {
                if (has_site_) prefix = &page_site_;
            } else if (has_folder_) {
                prefix = &page_folder_;
            }
            if (prefix) return raw;
        }
        storage = correct_link(raw, d_.url, &*d_.base);
        return storage;
    }

    void read_page() {
        page_read_ = true;
        if (!d_.base) return;
        auto make = [this](std::string_view link, std::string& out) {
            std::string resolved = correct_link(link, d_.url, &*d_.base);
            if (resolved.size() < link.size() || resolved.compare(resolved.size() - link.size(), npos, link) != 0)
                return false;
            out = resolved.substr(0, resolved.size() - link.size());
            return true;
        };
        has_site_ = make("/x", page_site_);
        has_folder_ = make("x", page_folder_);
    }

    void write_image(int index) {
        std::string_view src, lazy, alt, title;
        int lazy_rank = 0;

        AttrScanner scanner(node_at(index));
        ScannedAttr a;
        while (scanner.next(a)) {
            if (a.value_start == npos || a.value_len == 0) continue;
            std::string_view name = scanner.name(a);
            std::string_view value = scanner.value(a);
            switch (name.size()) {
            case 3:
                if (src.empty() && eq_ignore_ascii_case(name, "src"))
                    src = value;
                else if (alt.empty() && eq_ignore_ascii_case(name, "alt"))
                    alt = value;
                break;
            case 5:
                if (title.empty() && eq_ignore_ascii_case(name, "title")) title = value;
                break;
            // Images loaded by a script when they scroll into view: the real address is in one of these, and src,
            // if there is one, is a placeholder.
            case 8:
                if (lazy_rank < 3 && eq_ignore_ascii_case(name, "data-src")) {
                    lazy = value;
                    lazy_rank = 3;
                }
                break;
            case 13:
                if (lazy_rank < 2 && eq_ignore_ascii_case(name, "data-lazy-src")) {
                    lazy = value;
                    lazy_rank = 2;
                } else if (lazy_rank < 1 && eq_ignore_ascii_case(name, "data-original")) {
                    lazy = value;
                    lazy_rank = 1;
                }
                break;
            default:
                break;
            }
        }

        const std::string* prefix;
        std::string_view url = resolve_url(lazy, prefix, image_storage_);
        if (!is_usable_url(url)) {
            url = resolve_url(src, prefix, image_storage_);
            if (!is_usable_url(url)) return;
        }

        begin_content('!');
        out_ += "![";
        line_empty_ = false;
        block_start_ = false;

        CowString decoded = decode(alt, true);
        std::string_view t = trim(decoded);
        if (!t.empty()) {
            ++link_depth_;
            write_text(t);
            --link_depth_;
            pending_space_ = false;
        }

        out_ += "](";
        write_url(prefix, url);
        if (!title.empty()) write_title(title);
        out_.push_back(')');
    }

    /// A checkbox that starts a list item makes it a task: "- [x] done".
    void write_checkbox(int index) {
        if (prefix_count_ == 0) return;
        int m = prefixes_[prefix_count_ - 1].marker;
        if (m == 0 || m == marker_definition) return;

        bool checkbox = false, checked = false;
        AttrScanner scanner(node_at(index));
        ScannedAttr a;
        while (scanner.next(a)) {
            std::string_view name = scanner.name(a);
            if (name.size() == 4 && a.value_start != npos && eq_ignore_ascii_case(name, "type"))
                checkbox = eq_ignore_ascii_case(trim(scanner.value(a)), "checkbox");
            else if (name.size() == 7 && eq_ignore_ascii_case(name, "checked"))
                checked = true;
        }
        if (!checkbox) return;

        begin_content('['); // the marker of the item
        out_ += checked ? "[x]" : "[ ]";
        line_empty_ = false;
        block_start_ = false;
        pending_space_ = true;
    }

    // ----- code -----

    /// <code>, <kbd>, <samp>, <tt>: a code span.
    void write_code(const NodeData& node) {
        std::string_view code = collect_text(node.inner_start, node.inner_end + 1, false);
        if (code.empty()) return;

        // the fence is one backtick longer than the longest run of them in the code
        std::size_t fence = longest_run(code, '`') + 1;
        bool pad = code.front() == '`' || code.back() == '`';

        begin_content('`');
        out_.append(fence, '`');
        if (pad) out_.push_back(' ');

        if (cell_depth_ > 0 && code.find('|') != npos) {
            // a table is split into cells before its code spans are read
            for (char c : code) {
                if (c == '|') out_.push_back('\\');
                out_.push_back(c);
            }
        } else {
            out_.append(code);
        }

        if (pad) out_.push_back(' ');
        out_.append(fence, '`');
        line_empty_ = false;
        block_start_ = false;
    }

    /// <pre>: a fenced code block, with the language of class="language-…".
    void write_pre(int index, const NodeData& node) {
        // the content of <xmp> is text as written, with its tags and character references
        bool raw = !raw_text_end(node.key).empty();
        std::string_view code = collect_text(node.inner_start, node.inner_end + 1, true, raw);

        // a line break right after <pre> is not part of its text
        if (!code.empty() && code.front() == '\n') code.remove_prefix(1);
        code = trim_end(code);
        if (code.empty()) return;

        std::string_view language = read_language(index, node);

        set_break(blank);
        start_line();

        std::size_t fence = std::max<std::size_t>(3, longest_run(code, '`') + 1);
        out_.append(fence, '`');
        out_.append(language);

        for (;;) {
            std::size_t line_end = code.find('\n');
            std::string_view l = line_end == npos ? code : code.substr(0, line_end);
            new_line(l.empty());
            out_.append(l);
            if (line_end == npos) break;
            code = code.substr(line_end + 1);
        }

        new_line(false);
        out_.append(fence, '`');
        line_empty_ = false;
        block_start_ = false;
        set_break(blank);
    }

    /// The language of a code block: class="language-x" or "lang-x" on the <pre> or on its <code>.
    std::string_view read_language(int index, const NodeData& node) const {
        std::string_view language = language_of(attribute(index, "class"));
        if (!language.empty() || static_cast<std::size_t>(index) + 1 >= d_.size()) return language;
        const NodeData& child = d_.node(static_cast<std::size_t>(index) + 1);
        return child.start < node.end && child.key == static_cast<int>(Tag::CODE.index())
                   ? language_of(attribute(index + 1, "class"))
                   : std::string_view();
    }

    // ----- breaks -----

    /// Asks for a break before the next content. Nothing is written until that content comes.
    void set_break(int level) {
        // Not between the cells of a table, and not before the first content of a list item.
        if (gap_ || marker_pending_ > 0) return;

        if (in_heading_) {
            // a heading is one line
            if (heading_pending_ == 0) pending_space_ = true;
            return;
        }

        // "**" and "[…](…)" do not reach over blocks: they end here and start again with the next text
        if (level >= line && wraps_opened_ > 0) close_wrappers();

        // <br><br> is a paragraph; where a block starts or ends anyway, a <br> adds nothing
        if (level == hard && break_ != none) level = break_ == hard ? blank : break_;

        if (level > break_) break_ = level;
        if (prefix_count_ < break_depth_) break_depth_ = prefix_count_;
        pending_space_ = false;
    }

    bool pending_any() const noexcept {
        return (break_ | marker_pending_ | heading_pending_ | wraps_to_open_ | close_risk_) != 0;
    }

    /// Before any content that is not text; next is its first char.
    void begin_content(char32_t next) {
        if (pending_any() || pending_space_) begin_content_slow(next);
    }

    /// Writes what was put off until some content comes: the break, the prefixes, a space, the inline pairs.
    void begin_content_slow(char32_t next) {
        if ((break_ | marker_pending_ | heading_pending_) != 0) {
            flush_block_start();
        } else if (pending_space_) {
            if (!line_empty_) out_.push_back(' ');
            pending_space_ = false;
        }

        if (close_risk_ != 0) {
            // "**" after a punctuation char ends the emphasis only before whitespace or punctuation
            // ("right-flanking"): in "**Note:**text" it would stay two asterisks.
            if (close_position_ == len() && !is_space_char(next) && !is_punctuation(next)) out_ += empty_comment;
            close_risk_ = 0;
        }

        if (wraps_to_open_ != 0) open_wrappers(next);
    }

    /// The same for what is not inline: a rule, a code block, a table row.
    void start_line() {
        if ((break_ | marker_pending_ | heading_pending_) != 0) flush_block_start();
        pending_space_ = false;
    }

    void flush_block_start() {
        int level = break_;
        break_ = none;
        pending_space_ = false;

        if (cell_depth_ > 0) {
            // A table cell is one line: a break in it is <br>, and of a list only the markers are left.
            if (level != none && !line_empty_) out_ += "<br>";
            write_markers(cell_prefix_base_);
            line_empty_ = true;
            break_depth_ = INT_MAX;
            return;
        }

        if (!out_.empty()) {
            switch (level) {
            case hard:
                out_ += "  \n";
                break;
            case line:
                out_.push_back('\n');
                break;
            case blank:
                out_.push_back('\n');
                write_blank_line();
                out_.push_back('\n');
                break;
            default:
                break;
            }
        }

        if (out_.empty() || level != none) {
            write_prefix();
            line_empty_ = true;
            block_start_ = true;
        } else {
            write_markers(0); // no new line (a list in a heading)
        }

        if (heading_pending_ != 0) {
            out_.append(static_cast<std::size_t>(heading_pending_), '#');
            out_.push_back(' ');
            heading_pending_ = 0;
            heading_start_ = len();
            block_start_ = false;
        }

        break_depth_ = INT_MAX;
    }

    /// A line break inside a block that is written as a whole (a code block, a table).
    void new_line(bool blank_line) {
        out_.push_back('\n');
        std::size_t start = out_.size();
        write_prefix();
        if (blank_line) {
            while (out_.size() > start && out_.back() == ' ') out_.pop_back();
        }
    }

    /// "## C #" would lose its "#": a run of '#' at the end, after a space, closes the heading.
    void escape_heading_end() {
        std::ptrdiff_t last = len() - 1;
        if (last < heading_start_ || out_[static_cast<std::size_t>(last)] != '#') return;
        std::ptrdiff_t run = last;
        while (run > heading_start_ && out_[static_cast<std::size_t>(run - 1)] == '#') --run;
        if (run > heading_start_ && out_[static_cast<std::size_t>(run - 1)] != ' ') return;
        out_.insert(static_cast<std::size_t>(run), 1, '\\');
    }

    // ----- prefixes: what every line of a list item or of a quote starts with -----

    /// Whether one more prefix of that width (2 for a quote) may be put before the lines.
    bool can_indent(int width) const { return prefix_count_ < max_prefix_depth && prefix_width_ + width <= max_prefix_width; }

    void push_prefix(int width, int marker, bool other) {
        prefixes_[static_cast<std::size_t>(prefix_count_++)] = Prefix{width, marker, other};
        prefix_width_ += width == 0 ? 2 : width;
        if (marker != 0) ++marker_pending_;
    }

    /// Returns false when the marker was never written: the item had no content.
    bool pop_prefix() {
        Prefix& prefix = prefixes_[static_cast<std::size_t>(--prefix_count_)];
        prefix_width_ -= prefix.width == 0 ? 2 : prefix.width;
        if (prefix.marker == 0) return true;
        --marker_pending_;
        return false;
    }

    void write_prefix() {
        for (int p = 0; p < prefix_count_; ++p) {
            Prefix& prefix = prefixes_[static_cast<std::size_t>(p)];
            if (prefix.marker != 0)
                write_marker(prefix);
            else if (prefix.width == 0)
                out_ += "> ";
            else
                out_.append(static_cast<std::size_t>(prefix.width), ' ');
        }
    }

    void write_markers(int from) {
        for (int p = from; p < prefix_count_; ++p) {
            Prefix& prefix = prefixes_[static_cast<std::size_t>(p)];
            if (prefix.marker != 0) write_marker(prefix);
        }
    }

    void write_marker(Prefix& prefix) {
        switch (prefix.marker) {
        case marker_bullet:
            out_ += prefix.other ? "* " : "- ";
            break;
        case marker_definition:
            out_ += ": ";
            break;
        default:
            out_ += std::to_string(prefix.marker - marker_number);
            out_ += prefix.other ? ") " : ". ";
            break;
        }
        prefix.marker = 0;
        --marker_pending_;
    }

    /// The blank line between two blocks: a quote goes on over it (">"), an indent is not needed.
    void write_blank_line() {
        int depth = std::min(break_depth_, prefix_count_);
        std::size_t start = out_.size();
        for (int p = 0; p < depth; ++p) {
            const Prefix& prefix = prefixes_[static_cast<std::size_t>(p)];
            if (prefix.width == 0)
                out_ += "> ";
            else
                out_.append(static_cast<std::size_t>(prefix.width), ' ');
        }
        while (out_.size() > start && out_.back() == ' ') out_.pop_back();
    }

    // ----- inline pairs: ** * ~~ <sub> <sup> " and links -----

    static int bit(Md kind) { return 1 << (static_cast<int>(kind) - static_cast<int>(Md::Strong)); }

    bool activate(Md kind) {
        int b = bit(kind);
        if ((active_ & b) != 0) return false;
        active_ |= b;
        wraps_[static_cast<std::size_t>(wrap_count_++)] = Wrapper{kind, false};
        ++wraps_to_open_;
        return true;
    }

    void deactivate(Md kind) {
        bool opened = wraps_[static_cast<std::size_t>(--wrap_count_)].opened;
        active_ &= ~bit(kind);
        if (opened) {
            --wraps_opened_;
            write_close(kind); // right after the last text: a space seen since then goes after it
        } else {
            --wraps_to_open_;
        }
    }

    static char32_t first_char(Md kind) {
        switch (kind) {
        case Md::Strong: case Md::Em: return '*';
        case Md::Del: return '~';
        case Md::Quote: return '"';
        case Md::Link: return '[';
        default: return '<';
        }
    }

    /// Starts the pairs that are not written yet; next is the first char of the content after them.
    void open_wrappers(char32_t next) {
        bool in_run = false; // the last thing written is "*" or "**" of this call: the next one goes on the same run

        for (int w = 0; w < wrap_count_; ++w) {
            Wrapper& wrapper = wraps_[static_cast<std::size_t>(w)];
            if (wrapper.opened) continue;
            wrapper.opened = true;
            ++wraps_opened_;

            Md kind = wrapper.kind;
            if (kind != Md::Strong && kind != Md::Em && kind != Md::Del) {
                write_open(kind);
                in_run = false;
                continue;
            }

            std::string_view marker = kind == Md::Strong ? "**" : kind == Md::Em ? "*" : "~~";
            bool star = kind != Md::Del;
            if (star && in_run) {
                out_ += marker;
                continue;
            }

            // the char after the run of markers that starts here: "**" and "*" in a row are one run
            int after = w + 1;
            if (star) {
                while (after < wrap_count_ && (wraps_[static_cast<std::size_t>(after)].kind == Md::Strong ||
                                               wraps_[static_cast<std::size_t>(after)].kind == Md::Em))
                    ++after;
            }
            in_run = open_pair(kind, marker,
                               after < wrap_count_ ? first_char(wraps_[static_cast<std::size_t>(after)].kind) : next) &&
                     star;
        }
        wraps_to_open_ = 0;
    }

    void close_wrappers() {
        for (int w = wrap_count_ - 1; w >= 0; --w) {
            Wrapper& wrapper = wraps_[static_cast<std::size_t>(w)];
            if (!wrapper.opened) continue;
            wrapper.opened = false;
            ++wraps_to_open_;
            write_close(wrapper.kind);
        }
        wraps_opened_ = 0;
    }

    void write_open(Md kind) {
        switch (kind) {
        case Md::Sub:
            out_ += "<sub>";
            break;
        case Md::Sup:
            out_ += "<sup>";
            break;
        case Md::Quote:
            out_.push_back('"');
            break;
        default: // a link
            // "Look!" right before a link would make an image of it
            if (!out_.empty() && out_.back() == '!') {
                out_.back() = '\\';
                out_.push_back('!');
            }
            out_.push_back('[');
            ++link_depth_;
            break;
        }
    }

    void write_close(Md kind) {
        switch (kind) {
        case Md::Strong:
            close_pair(kind, "**");
            break;
        case Md::Em:
            close_pair(kind, "*");
            break;
        case Md::Del:
            close_pair(kind, "~~");
            break;
        case Md::Sub:
            out_ += "</sub>";
            break;
        case Md::Sup:
            out_ += "</sup>";
            break;
        case Md::Quote:
            out_.push_back('"');
            break;
        default: // a link
            --link_depth_;
            out_ += "](";
            write_url(link_prefix_, link_url_);
            if (title_length_ > 0)
                write_title(src_.substr(static_cast<std::size_t>(title_start_), static_cast<std::size_t>(title_length_)));
            out_.push_back(')');
            break;
        }
    }

    /// Starts "**", "*" or "~~"; after is the char that follows the run of markers it starts. Returns false when
    /// nothing is written: the pair goes on from the same one that has just ended.
    bool open_pair(Md kind, std::string_view marker, char32_t after) {
        // <b>a</b><b>b</b>: "**a****b**" is not read as two bold words; the two are written as one, "**ab**"
        if (last_close_ == kind && last_close_position_ == len() - static_cast<std::ptrdiff_t>(marker.size())) {
            out_.resize(out_.size() - marker.size());
            last_close_ = Md::Inline;
            return false;
        }

        // "**" before a punctuation char starts emphasis only after whitespace or punctuation ("left-flanking"):
        // in "text**(x)**" it would stay two asterisks.
        if (!line_empty_ && !out_.empty() && is_punctuation(after)) {
            char32_t before = unit_before(out_, out_.size());
            if (!is_space_char(before) && !is_punctuation_or_symbol(before)) out_ += empty_comment;
        }

        out_ += marker;
        return true;
    }

    void close_pair(Md kind, std::string_view marker) {
        // What decides whether the run of markers this one is part of ends the emphasis is the char before the run.
        bool same_run = close_position_ == len() && close_marker_ == marker[0];
        bool risk = same_run ? close_risk_ != 0 : !out_.empty() && is_punctuation(unit_before(out_, out_.size()));

        last_close_ = kind;
        last_close_position_ = len();
        out_ += marker;

        close_position_ = len();
        close_marker_ = marker[0];
        close_risk_ = risk ? 1 : 0;
    }

    /// The address of a link, prefix and url in a row: without spaces, and with parentheses only when they pair up.
    void write_url(const std::string* prefix, std::string_view url) {
        int open = 0;
        if (prefix && prefix->find_first_of("()") != npos) open = count_parentheses(*prefix, open);
        if (open >= 0) open = count_parentheses(url, open);
        bool paired = open == 0;

        if (prefix) write_url_part(*prefix, paired);
        write_url_part(url, paired);
    }

    void write_url_part(std::string_view url, bool paired) {
        std::size_t run = 0; // the chars from here on are written as they are
        for (std::size_t i = 0; i < url.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(url[i]);
            std::string_view replacement;
            switch (c) {
            case ' ': replacement = "%20"; break;
            case '<': replacement = "%3C"; break;
            case '>': replacement = "%3E"; break;
            case '\\': replacement = "%5C"; break;
            case '(':
                if (paired) continue;
                replacement = "%28";
                break;
            case ')':
                if (paired) continue;
                replacement = "%29";
                break;
            default:
                if (c > ' ') continue;
                break; // tabs and line breaks are not part of an address
            }
            out_.append(url.substr(run, i - run));
            out_.append(replacement);
            run = i + 1;
        }
        out_.append(url.substr(run));
    }

    /// The title of a link or of an image: ' "title"' after its address.
    void write_title(std::string_view raw) {
        CowString decoded = decode(raw, true);
        std::string_view title = trim(decoded);
        if (title.empty()) return;
        out_ += " \"";
        for (char ch : title) {
            unsigned char c = static_cast<unsigned char>(ch);
            if (c == '"' || c == '\\') out_.push_back('\\');
            out_.push_back(c < ' ' ? ' ' : ch); // one line
        }
        out_.push_back('"');
    }

    // ----- text -----

    /// Writes text (no markup, references decoded): whitespace collapsed to single spaces, and a backslash before
    /// every char that Markdown would read as its own where it stands. Chars that are safe there are left alone:
    /// "snake_case", "a * b", "2 < 3", "AT&T", "[1]".
    void write_text(std::string_view t) {
        for (std::size_t i = 0; i < t.size(); ++i) {
            unsigned char c = static_cast<unsigned char>(t[i]);
            std::size_t size = 1;
            char32_t unit = c;
            if (c >= 0x80) {
                Utf8Char ch = decode_utf8(t, i);
                size = ch.size;
                unit = ch.c > 0xFFFF ? 0xD800 : ch.c;
            }

            if (c <= ' ' || (c >= 0x80 && is_whitespace(unit))) {
                pending_space_ = true;
                // The indent of the source (a line break and a run of spaces between two tags) is passed over at once.
                if (i + size < t.size() && static_cast<unsigned char>(t[i + size]) <= ' ') {
                    std::size_t j = i + size;
                    while (j < t.size() && (t[j] == ' ' || t[j] == '\n' || t[j] == '\t' || t[j] == '\r')) ++j;
                    if (j == t.size()) return;
                    i = j - 1;
                } else {
                    i += size - 1;
                }
                continue;
            }

            if (pending_any()) {
                begin_content_slow(unit);
            } else if (pending_space_) {
                if (!line_empty_) out_.push_back(' ');
                pending_space_ = false;
            }

            if (c < 0x80) {
                if (block_start_) {
                    std::size_t last = block_start(t, i);
                    if (last != npos) {
                        i = last;
                        line_empty_ = false;
                        block_start_ = false;
                        continue;
                    }
                }

                // "[text]" is plain text until "(", "[" or ":" comes right after it
                if (bracket_ == len() - 1 && (c == '(' || c == '[' || c == ':')) {
                    out_.back() = '\\';
                    out_.push_back(']');
                }

                if (is_special(c)) {
                    escape(t, i, static_cast<char>(c));
                    line_empty_ = false;
                    block_start_ = false;
                    continue;
                }
                out_.push_back(static_cast<char>(c));
            } else {
                out_.append(t.substr(i, size));
                i += size - 1;
            }
            line_empty_ = false;
            block_start_ = false;
        }
    }

    /// Writes one of the special chars, with a backslash where it would not be plain text.
    void escape(std::string_view t, std::size_t i, char c) {
        char32_t next = unit_at(t, i + 1); // 0: not known, the text goes on in another tag
        char32_t previous = out_.empty() ? U'\n' : unit_before(out_, out_.size());
        bool esc;

        switch (c) {
        case '\\':
            // a backslash is plain text unless it stands before something it could escape
            esc = next == 0 || (next < 128 && is_punctuation_or_symbol(next));
            break;
        case '*':
            // emphasis needs a "*" that touches a word: "2 * 3" is plain text
            esc = line_empty_ || previous != ' ' || next == 0 || !is_space_char(next);
            break;
        case '_':
            // inside a word "_" is plain text: snake_case
            esc = !is_letter_or_digit(previous) || !is_letter_or_digit(next);
            break;
        case '[':
            // in a list item "[ ]" and "[x]" would be read as the checkbox of a task
            esc = link_depth_ > 0 || (prefix_count_ > 0 && is_task_box(t, i));
            break;
        case ']':
            esc = link_depth_ > 0;
            if (!esc) bracket_ = len();
            break;
        case '<':
            // a tag or an autolink: "2 < 3" is plain text
            esc = next == 0 || (next < 128 && is_ascii_alpha(static_cast<unsigned char>(next))) || next == '/' ||
                  next == '!' || next == '?';
            break;
        case '&':
            esc = is_reference(t, i);
            break;
        case '|':
            esc = cell_depth_ > 0;
            break;
        case '~':
            // strikethrough is "~~": "~5 minutes" is plain text
            esc = next == '~' || previous == '~';
            break;
        default: // '`'
            esc = true;
            break;
        }

        if (esc) out_.push_back('\\');
        out_.push_back(c);
    }

    /// The first char of a block: what would start a heading, a list, a quote, a rule or a table there gets a
    /// backslash. Returns the index of the last char written when more than the backslash was written, else npos.
    std::size_t block_start(std::string_view t, std::size_t i) {
        char c = t[i];
        char32_t next = unit_at(t, i + 1);

        switch (c) {
        case '#': {
            // "# heading": up to six '#' and a space
            std::size_t end = i + 1;
            while (end < t.size() && t[end] == '#') ++end;
            if (end - i <= 6 && (end == t.size() || space_at_pos(t, end))) out_.push_back('\\');
            break;
        }
        case '>':
            out_.push_back('\\');
            break;
        case '+':
            if (next == 0 || is_space_char(next)) out_.push_back('\\');
            break;
        case '-':
            if (next == 0 || is_space_char(next) || is_rule_line(t, i)) out_.push_back('\\');
            break;
        case '=': case '|': case ':':
            if (is_rule_line(t, i)) out_.push_back('\\');
            break;
        default:
            if (c >= '0' && c <= '9') {
                // "1. item", "1) item": up to nine digits
                std::size_t end = i + 1;
                while (end < t.size() && end - i < 9 && is_digit(static_cast<unsigned char>(t[end]))) ++end;
                if (end < t.size() && (t[end] == '.' || t[end] == ')') && (end + 1 == t.size() || space_at_pos(t, end + 1))) {
                    out_.append(t.substr(i, end - i));
                    out_.push_back('\\');
                    out_.push_back(t[end]);
                    return end;
                }
            }
            break;
        }
        return npos;
    }

    // ----- tables: a table of data is written as a GitHub table, any other one as the blocks in its cells -----

    void open_table(int index, const NodeData& node, bool container) {
        if (in_table_) return;
        set_break(blank);
        if (!container) return;

        if (in_heading_ || cell_depth_ > 0 || !scan_table(index, node)) {
            push(node, Md::Block);
            return;
        }
        in_table_ = true;
        gap_ = true;
        push(node, Md::Table);
    }

    void close_table() {
        if (table_.row_open) end_row();
        in_table_ = false;
        gap_ = false;
        clear_covered();
        set_break(blank);
    }

    void open_row(const NodeData& node, bool container) {
        if (!in_table_) {
            set_break(blank);
            if (container) push(node, Md::Block);
            return;
        }
        if (cell_depth_ > 0) return;
        if (table_.row_open) end_row();
        begin_row(container ? node.end : table_.end);
    }

    void open_cell(int index, const NodeData& node, bool container) {
        if (!in_table_) {
            set_break(blank);
            if (container) push(node, Md::Block);
            return;
        }
        if (cell_depth_ > 0) {
            pending_space_ = true;
            return;
        }
        if (!table_.row_open) begin_row(table_.end); // a cell outside any <tr>

        int colspan = 1, rowspan = 1;
        if (table_.spans) read_spans(index, colspan, rowspan);

        // the columns a cell of a row above reaches down to
        int free = first_free(table_.column);
        for (; table_.column < free; ++table_.column) out_ += "  |";

        out_.push_back(' ');
        cell_depth_ = 1;
        gap_ = false;
        cell_prefix_base_ = prefix_count_;
        line_empty_ = true;
        block_start_ = false;
        pending_space_ = false;
        break_ = none;

        if (container)
            push(node, Md::TableCell, colspan, rowspan);
        else
            close_cell(colspan, rowspan);
    }

    void close_cell(int colspan, int rowspan) {
        if (wraps_opened_ > 0) close_wrappers();
        pending_space_ = false;
        break_ = none;
        break_depth_ = INT_MAX;

        out_ += " |";
        for (int c = 1; c < colspan; ++c) out_ += "  |";

        if (rowspan > 1) cover(table_.column, colspan, rowspan);
        table_.column += colspan;

        cell_depth_ = 0;
        gap_ = true;
        line_empty_ = false;
    }

    /// <caption>: a paragraph before the table.
    bool open_caption(const NodeData& node, bool container) {
        if (!in_table_) {
            set_break(blank);
            if (container) push(node, Md::Block);
            return false;
        }
        if (!container) return false;
        if (cell_depth_ > 0 || table_.row_open || table_.rows > 0) return true; // no place for it after the rows

        gap_ = false;
        push(node, Md::Caption);
        return false;
    }

    void begin_row(int row_end) {
        if (table_.rows == 0 && !table_.header_row) {
            // a Markdown table starts with a heading row: an empty one when the table has none
            start_line();
            write_cells(table_.columns, "  |");
            new_line(false);
            write_cells(table_.columns, " --- |");
            break_ = line;
        }

        start_line();
        out_.push_back('|');
        table_.row_open = true;
        table_.row_end = row_end;
        table_.column = 0;
        line_empty_ = false;
        block_start_ = false;
    }

    void end_row() {
        // every row has all the columns
        for (; table_.column < table_.columns; ++table_.column) out_ += "  |";

        table_.row_open = false;
        uncover_row(0);

        if (table_.rows == 0 && table_.header_row) {
            new_line(false);
            write_cells(table_.columns, " --- |");
        }

        ++table_.rows;
        break_ = line;
    }

    void write_cells(int count, std::string_view cell) {
        out_.push_back('|');
        for (int c = 0; c < count; ++c) out_ += cell;
    }

    // ----- rowspan -----

    /// The first column from column on that no cell of a row above covers.
    int first_free(int column) const {
        while (column < covered_count_ && covered_[static_cast<std::size_t>(column)] > 0) ++column;
        return column;
    }

    /// A cell at column also takes the place of cells in the rows below.
    void cover(int column, int colspan, int rowspan) {
        int end = column + colspan;
        if (static_cast<std::size_t>(end) > covered_.size())
            covered_.resize(std::max(static_cast<std::size_t>(end), covered_.size() * 2));
        if (end > covered_count_) {
            std::fill(covered_.begin() + covered_count_, covered_.begin() + end, 0);
            covered_count_ = end;
        }
        for (int c = column; c < end; ++c) covered_[static_cast<std::size_t>(c)] = rowspan;
    }

    /// Ends a row for the cells that reach down from it and from the rows above. Returns the width of the row:
    /// width, or more if a cell from above covers a column further to the right.
    int uncover_row(int width) {
        for (int c = 0; c < covered_count_; ++c) {
            int& n = covered_[static_cast<std::size_t>(c)];
            if (n <= 0) continue;
            if (c >= width) width = c + 1;
            --n;
        }
        return width;
    }

    void clear_covered() {
        std::fill(covered_.begin(), covered_.begin() + covered_count_, 0);
        covered_count_ = 0;
    }

    void read_spans(int index, int& colspan, int& rowspan) const {
        colspan = 1;
        rowspan = 1;
        AttrScanner scanner(node_at(index));
        ScannedAttr a;
        while (scanner.next(a)) {
            std::string_view name = scanner.name(a);
            if (name.size() != 7 || a.value_start == npos) continue;
            // the limits of the HTML standard
            if (eq_ignore_ascii_case(name, "colspan"))
                colspan = parse_span(scanner.value(a), 1000);
            else if (eq_ignore_ascii_case(name, "rowspan"))
                rowspan = parse_span(scanner.value(a), 65534);
        }
    }

    static int parse_span(std::string_view value, int max) {
        value = trim_start(value);
        int span = 0;
        for (char c : value) {
            if (!is_digit(static_cast<unsigned char>(c))) break;
            span = span * 10 + (c - '0');
            if (span > max) return max;
        }
        return span == 0 ? 1 : span;
    }

    // ----- what kind of table -----

    /// Reads the table once before it is written: how many columns it has, whether its first row is a heading row,
    /// and whether it is a table of data at all. Returns false for a table that is written as plain blocks: one with
    /// a table inside or with a single column (a page layout), one row of blocks, role="presentation". The rows and
    /// cells are counted exactly as they are written afterwards.
    bool scan_table(int index, const NodeData& table) {
        const int count = static_cast<int>(d_.size());
        int end = table.end;
        int cell_end = -1;
        TableScan scan;

        for (int j = index + 1; j < count; ++j) {
            const NodeData& node = d_.node(static_cast<std::size_t>(j));
            if (node.start > end) break;

            int key = node.key;
            if (key < 0) continue;
            Md kind = kinds()[static_cast<std::size_t>(key)];
            if (kind == Md::Inline) continue;

            if (scan.row_open && node.start > scan.row_end && node.start > cell_end && !end_scan_row(scan)) {
                clear_covered();
                return false;
            }

            switch (kind) {
            case Md::Table:
                clear_covered();
                return false;

            case Md::Skip:
                while (j + 1 < count && d_.node(static_cast<std::size_t>(j + 1)).start <= node.end) ++j;
                break;

            case Md::TableRow:
                if (node.start < cell_end) break;
                if (scan.row_open && !end_scan_row(scan)) {
                    clear_covered();
                    return false;
                }
                begin_scan_row(scan, node.inner_start > 0 && node.inner_end > 0 ? node.end : end);
                scan.row_in_head = node.parent >= 0 &&
                                   d_.node(static_cast<std::size_t>(node.parent)).key == static_cast<int>(Tag::THEAD.index());
                break;

            case Md::TableCell: {
                if (node.start < cell_end) break;
                if (!scan.row_open) begin_scan_row(scan, end);

                int colspan = 1, rowspan = 1;
                std::size_t open_end = open_tag_end(node);
                if (index_fold(src_.substr(static_cast<std::size_t>(node.start), open_end - static_cast<std::size_t>(node.start)),
                               "span") != npos) {
                    read_spans(j, colspan, rowspan);
                    if (colspan > 1 || rowspan > 1) scan.spans = true;
                }

                scan.column = first_free(scan.column);
                if (rowspan > 1) cover(scan.column, colspan, rowspan);
                scan.column += colspan;

                ++scan.cells;
                ++scan.row_cells;
                if (key != static_cast<int>(Tag::TH.index())) scan.row_all_headings = false;
                cell_end = node.end;
                break;
            }

            case Md::Block: case Md::Heading: case Md::Pre: case Md::Hr: case Md::List: case Md::OrderedList:
            case Md::ListItem: case Md::Blockquote: case Md::Term: case Md::Definition:
                if (node.start < cell_end) scan.blocks = true;
                break;

            default:
                break;
            }
        }

        bool fits = !scan.row_open || end_scan_row(scan);
        clear_covered();

        if (!fits || scan.columns < 2 || (scan.rows == 1 && !scan.header_row && scan.blocks)) return false;

        std::string_view role = trim(attribute(index, "role"));
        if (eq_ignore_ascii_case(role, "presentation") || eq_ignore_ascii_case(role, "none")) return false;

        pad_budget_ -= padding_cost(scan);

        table_ = TableState{};
        table_.end = end;
        table_.columns = scan.columns;
        table_.header_row = scan.header_row;
        table_.spans = scan.spans;
        return true;
    }

    std::size_t open_tag_end(const NodeData& node) const {
        std::int32_t e = node.inner_start > 0 && node.inner_end > 0 ? node.inner_start - 1 : node.end;
        return std::min(static_cast<std::size_t>(e), src_.size());
    }

    static void begin_scan_row(TableScan& scan, int row_end) {
        scan.row_open = true;
        scan.row_end = row_end;
        scan.column = 0;
        scan.row_cells = 0;
        scan.row_in_head = false;
        scan.row_all_headings = true;
    }

    /// Ends a row of the scan. False when the table already needs more padding than the page may get: the empty
    /// cells only grow from row to row, so it is written as blocks, and the scan stops here (which keeps it linear).
    bool end_scan_row(TableScan& scan) {
        int width = uncover_row(scan.column);
        if (width > scan.columns) scan.columns = width;

        // the heading row: the row of a <thead>, or a first row of <th> only
        if (scan.rows == 0) scan.header_row = scan.row_in_head || (scan.row_cells > 0 && scan.row_all_headings);

        ++scan.rows;
        scan.row_open = false;
        return padding_cost(scan) <= pad_budget_;
    }

    /// The chars the empty cells of the table and its delimiter row add to the Markdown.
    static long long padding_cost(const TableScan& scan) {
        long long empty = static_cast<long long>(scan.rows) * scan.columns - scan.cells;
        return empty * 3 + scan.columns * 12LL;
    }
};

/// The Markdown of source[start..end]; first is the first tag that starts in it, root the tag that was asked for,
/// or -1.
std::string convert(const DocumentData& d, int first, int root, long long start, long long end,
                    const MarkdownOptions& options) {
    long long size = static_cast<long long>(d.source.size());
    if (end >= size) end = size - 1;
    if (start > end) return {};
    // the padding budget of the tables counts the page as .NET does, in UTF-16 code units
    long long length = static_cast<long long>(
        count_utf16(slice(d.source, static_cast<std::size_t>(start), static_cast<std::size_t>(end + 1))));
    Converter converter(d, options, length);
    return converter.run(first, root, static_cast<int>(start), static_cast<int>(end));
}

} // namespace
} // namespace detail

std::string Node::markdown(const MarkdownOptions& options) const {
    const detail::NodeData& n = detail::data(*this);
    int i = static_cast<int>(index());
    return detail::convert(detail::doc(*this), i, i, n.start, n.end, options);
}

std::string Document::markdown(const MarkdownOptions& options) const {
    return detail::convert(*d_, 0, -1, 0, static_cast<long long>(INT_MAX), options);
}

std::string html_to_markdown(std::string_view html, const MarkdownOptions& options) {
    if (html.empty()) return {};
    return Document::parse_view(html).markdown(options);
}

} // namespace fasthtmlparser
