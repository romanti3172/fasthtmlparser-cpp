// Forms: the form of a tag, and what a browser sends when it is submitted (the HTML form-submission rules), as
// z3l.FastHtmlParser's HtmlForm.

#include <algorithm>
#include <climits>

#include "chars.hpp"
#include "document_data.hpp"

namespace fasthtmlparser {

namespace detail {
namespace {

bool is(const Node& n, Tag tag) noexcept { return data(n).key == tag.index(); }

bool is_control(const Node& n) noexcept {
    std::int16_t k = data(n).key;
    return k == Tag::INPUT.index() || k == Tag::SELECT.index() || k == Tag::TEXTAREA.index() ||
           k == Tag::BUTTON.index();
}

/// The form owner of a tag, as a browser finds it: the form attribute first, then the nearest enclosing form.
std::optional<Node> owner(const Node& n) {
    if (is_control(n) && has_attribute(n, attr::FORM)) {
        CowString id = n.attr(attr::FORM);
        if (id.empty()) return std::nullopt;
        const DocumentData& d = doc(n);
        for (std::size_t i = 0; i < d.size(); ++i) {
            Node t = d.at(i);
            if (any().id(id).matches(t)) return is(t, Tag::FORM) ? std::optional<Node>(t) : std::nullopt;
        }
        return std::nullopt;
    }
    return n.parent_matching(by(Tag::FORM));
}

/// The attribute trimmed and in lower case, as .NET's Trim().ToLowerInvariant().
std::string lower_trimmed(const Node& n, std::string_view attribute) {
    CowString value = n.attr(attribute);
    return lower_invariant(trim(value)).str();
}

std::string input_type(const Node& input) { return lower_trimmed(input, attr::TYPE); }

std::string_view button_type(const Node& button) {
    std::string type = lower_trimmed(button, attr::TYPE);
    if (type == "reset") return "reset";
    if (type == "button") return "button";
    return "submit";
}

std::string strip_line_breaks(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value)
        if (c != '\r' && c != '\n') out.push_back(c);
    return out;
}

/// The value of an input as a browser sanitizes it: text fields drop line breaks, url and email also trim.
std::string input_value(const Node& input, std::string_view type) {
    CowString value = input.attr(attr::VALUE);
    if (type == "url" || type == "email") {
        std::string v = strip_line_breaks(value);
        auto trimmed = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; };
        std::size_t from = 0, to = v.size();
        while (from < to && trimmed(v[from])) ++from;
        while (to > from && trimmed(v[to - 1])) --to;
        return v.substr(from, to - from);
    }
    if (type == "hidden" || type == "checkbox" || type == "radio" || type == "number" || type == "range" ||
        type == "color" || type == "date" || type == "month" || type == "week" || type == "time" ||
        type == "datetime-local")
        return std::move(value).str();
    // "", text, search, tel, password, and an unknown type, which is a text field
    return strip_line_breaks(value);
}

/// The text of a textarea: character references decoded, a line break right after the start tag dropped.
std::string textarea_value(const Node& textarea) {
    // the content as written (body() trims it), line breaks normalized to LF by the decoder
    const NodeData& d = data(textarea);
    if (d.inner_start <= 0 || d.inner_end <= 0) return {};
    std::size_t from = static_cast<std::size_t>(d.inner_start), to = static_cast<std::size_t>(d.inner_end) + 1;
    std::string_view source = doc(textarea).source;
    to = std::min(to, source.size());
    if (from >= to) return {};
    std::string text = decode(source.substr(from, to - from), false).str();
    if (!text.empty() && text.front() == '\n') text.erase(0, 1);
    return text;
}

/// int.TryParse of .NET (NumberStyles.Integer): optional whitespace, an optional sign, digits; 1 when it is not a
/// number or not above 0.
int display_size(const Node& select) {
    CowString value = select.attr(attr::SIZE);
    std::string_view s = trim(value);
    auto white = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
    std::size_t i = 0, end = s.size();
    while (i < end && white(s[i])) ++i;
    while (end > i && white(s[end - 1])) --end;
    bool negative = false;
    if (i < end && (s[i] == '+' || s[i] == '-')) negative = s[i++] == '-';
    if (i == end) return 1;
    long long n = 0;
    for (; i < end; ++i) {
        if (!is_digit(static_cast<unsigned char>(s[i]))) return 1;
        n = n * 10 + (s[i] - '0');
        if (n > static_cast<long long>(INT_MAX) + 1) return 1;
    }
    if (negative) n = -n;
    if (n > INT_MAX || n < INT_MIN || n <= 0) return 1;
    return static_cast<int>(n);
}

std::string option_value(const Node& option) {
    if (has_attribute(option, attr::VALUE)) return option.attr(attr::VALUE).str();
    return option.text().str();
}

bool is_disabled_option(const Node& option) {
    if (has_attribute(option, attr::DISABLED)) return true;
    std::optional<Node> parent = option.parent();
    return parent && is(*parent, Tag::OPTGROUP) && has_attribute(*parent, attr::DISABLED);
}

/// disabled, or inside a <fieldset disabled> but not inside the first <legend> of that fieldset.
bool is_disabled(const Node& control) {
    if (has_attribute(control, attr::DISABLED)) return true;
    Node child = control;
    for (std::optional<Node> parent = control.parent(); parent; child = *parent, parent = parent->parent()) {
        if (!is(*parent, Tag::FIELDSET) || !has_attribute(*parent, attr::DISABLED)) continue;
        std::optional<Node> legend;
        for (const Node& c : parent->children())
            if (is(c, Tag::LEGEND)) {
                legend = c;
                break;
            }
        if (!legend || !(*legend == child)) return true;
    }
    return false;
}

/// Line breaks as CR LF, as a browser sends them.
std::string normalize_line_breaks(std::string_view s) {
    if (s.find_first_of("\r\n") == npos) return std::string(s);
    std::string out;
    out.reserve(s.size() + 8);
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\r') {
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
            out += "\r\n";
        } else if (c == '\n') {
            out += "\r\n";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

void add(std::vector<FormField>& fields, std::string_view name, std::string_view value) {
    fields.push_back(FormField{normalize_line_breaks(name), normalize_line_breaks(value)});
}

void add_selected(std::vector<FormField>& fields, const Node& select, std::string_view name) {
    std::vector<Node> options = select.find_all(by(Tag::OPTION));
    if (has_attribute(select, attr::MULTIPLE)) {
        for (const Node& o : options)
            if (has_attribute(o, attr::SELECTED) && !is_disabled_option(o)) add(fields, name, option_value(o));
        return;
    }

    // one option at most: the last selected one; with none, a drop-down (display size 1) selects the first enabled one
    std::optional<Node> chosen;
    for (auto it = options.rbegin(); it != options.rend(); ++it)
        if (has_attribute(*it, attr::SELECTED)) {
            chosen = *it;
            break;
        }
    if (!chosen && display_size(select) == 1)
        for (const Node& o : options)
            if (!is_disabled_option(o)) {
                chosen = o;
                break;
            }
    if (chosen && !is_disabled_option(*chosen)) add(fields, name, option_value(*chosen));
}

} // namespace
} // namespace detail

using detail::data;
using detail::doc;

std::optional<Form> Node::form() const {
    if (detail::is(*this, Tag::FORM)) return Form(*this);
    std::optional<Node> owner = detail::owner(*this);
    if (!owner) return std::nullopt;
    return Form(*owner);
}

std::vector<Form> Node::forms() const {
    std::vector<Form> out;
    for (const Node& n : find_all(by(Tag::FORM))) out.push_back(Form(n));
    return out;
}

std::vector<Form> Document::forms() const {
    std::vector<Form> out;
    for (const Node& n : find_all(by(Tag::FORM))) out.push_back(Form(n));
    return out;
}

std::string Form::action() const {
    const detail::DocumentData& d = doc(node_);
    return detail::correct_link(node_.attr_raw(attr::ACTION), d.url, d.base ? &*d.base : nullptr);
}

std::string_view Form::method() const {
    std::string method = detail::lower_trimmed(node_, attr::METHOD);
    if (method == "post") return "post";
    if (method == "dialog") return "dialog";
    return "get";
}

std::string_view Form::enctype() const {
    std::string enctype = detail::lower_trimmed(node_, attr::ENCTYPE);
    if (enctype == "multipart/form-data") return "multipart/form-data";
    if (enctype == "text/plain") return "text/plain";
    return "application/x-www-form-urlencoded";
}

std::vector<Node> Form::controls() const {
    std::vector<Node> out;
    const detail::DocumentData& d = doc(node_);
    for (std::size_t i = 0; i < d.size(); ++i) {
        Node n = d.at(i);
        if (!detail::is_control(n)) continue;
        std::optional<Node> owner = detail::owner(n);
        if (owner && *owner == node_) out.push_back(n);
    }
    return out;
}

std::vector<FormField> Form::fields(std::optional<Node> submitter) const {
    using detail::add;
    using detail::has_attribute;
    std::vector<Node> controls = this->controls();
    std::vector<FormField> fields;
    fields.reserve(controls.size());
    auto is_submitter = [&](const Node& n) { return submitter && *submitter == n; };

    // radio buttons with one name: only the last checked one is checked
    std::vector<std::pair<std::string, Node>> checked_radios;
    for (const Node& c : controls) {
        if (detail::is(c, Tag::INPUT) && detail::input_type(c) == "radio" && has_attribute(c, attr::CHECKED)) {
            std::string name = c.attr(attr::NAME).str();
            auto it = std::find_if(checked_radios.begin(), checked_radios.end(),
                                   [&](const auto& r) { return r.first == name; });
            if (it != checked_radios.end())
                it->second = c;
            else
                checked_radios.emplace_back(std::move(name), c);
        }
    }

    for (const Node& c : controls) {
        if (detail::is_disabled(c)) continue;
        CowString name = c.attr(attr::NAME);
        std::string_view n = name;

        if (detail::is(c, Tag::INPUT)) {
            std::string type = detail::input_type(c);
            if (type == "image") {
                if (!is_submitter(c)) continue;
                add(fields, n.empty() ? std::string("x") : std::string(n) + ".x", "0");
                add(fields, n.empty() ? std::string("y") : std::string(n) + ".y", "0");
            } else if (type == "submit") {
                if (is_submitter(c) && !n.empty()) add(fields, n, c.attr(attr::VALUE));
            } else if (type == "reset" || type == "button" || type == "file") {
                continue;
            } else if (type == "checkbox" || type == "radio") {
                if (n.empty() || !has_attribute(c, attr::CHECKED)) continue;
                if (type == "radio") {
                    auto it = std::find_if(checked_radios.begin(), checked_radios.end(),
                                           [&](const auto& r) { return r.first == n; });
                    if (it == checked_radios.end() || !(it->second == c)) continue;
                }
                if (has_attribute(c, attr::VALUE))
                    add(fields, n, c.attr(attr::VALUE));
                else
                    add(fields, n, "on");
            } else if (!n.empty()) {
                add(fields, n, detail::input_value(c, type));
            }
        } else if (detail::is(c, Tag::BUTTON)) {
            if (is_submitter(c) && !n.empty() && detail::button_type(c) == "submit") add(fields, n, c.attr(attr::VALUE));
        } else if (detail::is(c, Tag::SELECT)) {
            if (!n.empty()) detail::add_selected(fields, c, n);
        } else if (detail::is(c, Tag::TEXTAREA)) {
            if (!n.empty()) add(fields, n, detail::textarea_value(c));
        }
    }
    return fields;
}

std::string Form::to_string() const {
    std::string out;
    for (char c : method()) out.push_back(detail::to_upper_ascii(c));
    out.push_back(' ');
    out += action();
    return out;
}

std::string form_urlencoded(const std::vector<FormField>& fields) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    auto encode = [&](std::string_view s) {
        for (unsigned char b : s) {
            if (detail::is_alnum(b) || b == '*' || b == '-' || b == '.' || b == '_') {
                out.push_back(static_cast<char>(b));
            } else if (b == ' ') {
                out.push_back('+');
            } else {
                out.push_back('%');
                out.push_back(hex[b >> 4]);
                out.push_back(hex[b & 15]);
            }
        }
    };
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i) out.push_back('&');
        encode(fields[i].name);
        out.push_back('=');
        encode(fields[i].value);
    }
    return out;
}

} // namespace fasthtmlparser
