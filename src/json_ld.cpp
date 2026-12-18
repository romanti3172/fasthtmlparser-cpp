// JSON-LD: the <script type="application/ld+json"> blocks of a page read into items (StructuredData), as
// z3l.FastHtmlParser's JsonLdReader, StructuredData and StructuredItem do. A block is read as it is first; when that
// fails, the mistakes sites make are put right and it is read again.

#include "fasthtmlparser/structured_data.hpp"

#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include "chars.hpp"
#include "document_data.hpp"
#include "json_reader.hpp"
#include "links.hpp"

namespace fasthtmlparser {

namespace detail {

/// One item at the top of a block.
struct TopItem {
    const JsonValue* value;
    std::size_t position;
};

struct FoundItem {
    const JsonValue* value = nullptr;
    std::size_t position = 0;
};

struct StructuredState {
    std::deque<JsonValue> values; // the values of the blocks (a deque: the items point into it)
    std::vector<TopItem> tops;
    std::vector<StructuredDataError> errors;
    std::optional<Url> base; // the page URL

    mutable std::once_flag ids_once;
    mutable std::map<std::string, FoundItem, std::less<>> ids;

    const FoundItem* find_by_id(std::string_view id) const;
};

} // namespace detail

namespace {

using detail::FoundItem;
using detail::StructuredState;

constexpr int max_array_depth = 8; // the arrays opened at the top of a block
constexpr int max_depth = 64;      // the depth find_all and find_by_id walk to

constexpr std::string_view schema_prefixes[] = {"https://schema.org/", "http://schema.org/", "https://www.schema.org/",
                                                "http://www.schema.org/", "schema:"};

// ----- the blocks -----

/// "application/ld+json", in any case, with spaces or with parameters after a ';'.
bool is_json_ld(std::string_view type) {
    if (type.empty()) return false;
    std::size_t semicolon = type.find(';');
    if (semicolon != std::string_view::npos) type = type.substr(0, semicolon);
    return detail::eq_ignore_ascii_case(detail::trim(type), "application/ld+json");
}

bool ends_with(std::string_view s, std::string_view end) noexcept {
    return s.size() >= end.size() && s.substr(s.size() - end.size()) == end;
}

/// The block without what wraps the JSON: spaces, <!-- -->, CDATA, a trailing ';' or ','.
std::string_view clean(std::string_view text) {
    for (;;) {
        std::size_t length = text.size();
        text = detail::trim(text);
        if (text.starts_with("<!--")) text.remove_prefix(4);
        if (ends_with(text, "-->")) text.remove_suffix(3);
        if (text.starts_with("<![CDATA[")) text.remove_prefix(9);
        if (ends_with(text, "]]>")) text.remove_suffix(3);
        // "//<![CDATA[" and "//]]>" are comments, which the reader skips
        while (!text.empty()) {
            char c = text.back();
            if (c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != ';' && c != ',') break;
            text.remove_suffix(1);
        }
        if (text.size() == length) return text;
    }
}

bool is_hex4(std::string_view s) noexcept {
    for (char h : s)
        if (!detail::is_hex(static_cast<unsigned char>(h))) return false;
    return true;
}

/// The text with what breaks JSON inside strings put right: control chars (a line break, a tab) escaped, \' made a
/// plain quote, a backslash before a char that is no escape made a backslash of its own. None when there was nothing
/// to change.
std::optional<std::string> repair(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 16);
    bool in_string = false, changed = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (!in_string) {
            if (c == '"') in_string = true;
            out.push_back(c);
            continue;
        }
        if (c == '"') {
            in_string = false;
            out.push_back(c);
        } else if (c == '\\') {
            char next = i + 1 < text.size() ? text[i + 1] : '\0';
            if (next == '"' || next == '\\' || next == '/' || next == 'b' || next == 'f' || next == 'n' || next == 'r' ||
                next == 't') {
                out.push_back(c);
                out.push_back(next);
                ++i;
            } else if (next == 'u' && i + 5 < text.size() && is_hex4(text.substr(i + 2, 4))) {
                out.append(text.substr(i, 6));
                i += 5;
            } else if (next == '\'') {
                out.push_back('\'');
                ++i;
                changed = true;
            } else {
                out += "\\\\";
                changed = true;
            }
        } else if (static_cast<unsigned char>(c) < 0x20) {
            switch (c) {
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: {
                static constexpr char hex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(hex[(c >> 4) & 0xF]);
                out.push_back(hex[c & 0xF]);
            }
            }
            changed = true;
        } else {
            out.push_back(c);
        }
    }
    if (!changed) return std::nullopt;
    return out;
}

bool try_read(std::string_view text, std::vector<JsonValue>& values, std::string* error) {
    std::string message;
    bool ok = detail::read_json_values(text, values, message);
    if (!ok && error) *error = std::move(message);
    return ok;
}

/// The values of the block; when it cannot be read, those read before the mistake and its message in error (empty
/// when it was read).
std::vector<JsonValue> read_values(std::string_view text, std::string& error, bool decoded = false) {
    std::vector<JsonValue> values;
    error.clear();
    if (try_read(text, values, &error)) return values;

    // raw line breaks and tabs in strings, \' and other escapes JSON does not have
    std::vector<JsonValue> partial = std::move(values);
    std::optional<std::string> repaired = repair(text);
    if (repaired) {
        std::vector<JsonValue> second;
        if (try_read(*repaired, second, nullptr)) {
            error.clear();
            return second;
        }
        if (second.size() > partial.size()) partial = std::move(second);
    }

    // {...},{...}: objects with commas between them, as if in an array
    if (!text.empty() && text[0] == '{') {
        std::string wrapped;
        std::string_view inner = repaired ? std::string_view(*repaired) : text;
        wrapped.reserve(inner.size() + 2);
        wrapped.push_back('[');
        wrapped.append(inner);
        wrapped.push_back(']');
        std::vector<JsonValue> third;
        if (try_read(wrapped, third, nullptr)) {
            error.clear();
            return third;
        }
    }

    // the whole block escaped as HTML: {&quot;@type&quot;:&quot;Product&quot;}
    if (!decoded && partial.empty() &&
        (text.find("&quot;") != std::string_view::npos || text.find("&#34;") != std::string_view::npos)) {
        CowString html = decode_html(text);
        std::string decoded_error;
        std::vector<JsonValue> fourth = read_values(clean(html), decoded_error, true);
        if (decoded_error.empty()) {
            error.clear();
            return fourth;
        }
        if (!fourth.empty()) partial = std::move(fourth);
    }
    return partial;
}

/// The items of a value: an object (or the items of its "@graph"), the objects of an array.
void add(const JsonValue& value, std::size_t position, std::vector<detail::TopItem>& items, int depth) {
    if (value.is_array()) {
        if (depth >= max_array_depth) return;
        for (const JsonValue& item : value.items()) add(item, position, items, depth + 1);
        return;
    }
    if (!value.is_object()) return;

    if (const JsonValue* graph = value.find("@graph")) {
        // the object itself only when it is an item too: {"@context":...,"@graph":[...]} is not
        if (value.contains("@type")) items.push_back({&value, position});
        if (depth < max_array_depth) add(*graph, position, items, depth + 1);
        return;
    }
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value.name(i) != "@context") {
            items.push_back({&value, position});
            return;
        }
    }
}

// ----- types, ids and values -----

std::string_view short_type(std::string_view type) {
    type = detail::trim(type);
    for (std::string_view prefix : schema_prefixes)
        if (detail::starts_with_ignore_ascii_case(type, prefix)) return type.substr(prefix.size());
    return type;
}

std::vector<std::string> types_of(const JsonValue& value) {
    std::vector<std::string> list;
    const JsonValue* type = value.find("@type");
    if (!type) return list;
    auto one = [&](const JsonValue& t) {
        if (!t.is_string() || t.text().empty()) return;
        std::string_view s = short_type(t.text());
        if (!s.empty()) list.emplace_back(s);
    };
    if (type->is_string()) {
        one(*type);
    } else if (type->is_array()) {
        for (const JsonValue& t : type->items()) one(t);
    }
    return list;
}

/// Whether the object has the type (given short); compared without the prefix and the case.
bool has_type(const JsonValue& value, std::string_view type) {
    const JsonValue* types = value.find("@type");
    if (!types) return false;
    auto same = [&](const JsonValue& t) {
        return t.is_string() && detail::equal_ordinal_ignore_case(short_type(t.text()), type);
    };
    if (types->is_string()) return same(*types);
    if (!types->is_array()) return false;
    for (const JsonValue& t : types->items())
        if (same(t)) return true;
    return false;
}

std::optional<std::string> id_of(const JsonValue& value) {
    const JsonValue* id = value.find("@id");
    if (!id || !id->is_string()) return std::nullopt;
    std::string_view text = detail::trim(id->text());
    if (text.empty()) return std::nullopt;
    return std::string(text);
}

/// An object that only points to an item: {"@id":"#product"}.
bool is_reference(const JsonValue& value) {
    if (!value.is_object() || value.size() == 0) return false;
    for (std::size_t i = 0; i < value.size(); ++i)
        if (value.name(i) != "@id") return false;
    return true;
}

std::optional<std::string> text_of(const JsonValue& value) {
    switch (value.kind()) {
    case JsonValue::Kind::String: {
        std::string_view text = value.text();
        if (text.empty()) return std::nullopt;
        CowString decoded = text.find('&') != std::string_view::npos ? decode_html(text) : CowString(text);
        std::string_view trimmed = detail::trim(decoded);
        if (trimmed.empty()) return std::nullopt;
        return std::string(trimmed);
    }
    case JsonValue::Kind::Number: return std::string(value.text());
    case JsonValue::Kind::True: return std::string("true");
    case JsonValue::Kind::False: return std::string("false");
    case JsonValue::Kind::Array:
        for (const JsonValue& item : value.items())
            if (auto first = text_of(item)) return first;
        return std::nullopt;
    case JsonValue::Kind::Object: {
        const JsonValue* inner = value.find("@value");
        return inner && !inner->is_object() ? text_of(*inner) : std::nullopt;
    }
    default: return std::nullopt;
    }
}

/// "1990", "1 990,50", "1,990.50", "1.990,50", "-5": the separator that comes last is the decimal one.
std::optional<Decimal> parse_number(const std::optional<std::string>& text) {
    if (!text || text->empty()) return std::nullopt;
    std::string buffer;
    int dots = 0, commas = 0, last_dot = -1, last_comma = -1;
    std::string_view s = *text;
    for (std::size_t i = 0; i < s.size();) {
        detail::Utf8Char ch = detail::decode_utf8(s, i);
        i += ch.size;
        char32_t c = ch.c;
        if (detail::is_whitespace(c) || c == '\'' || c == 0x2019) continue; // 1 990, 1'990, U+00A0, U+202F
        int length = static_cast<int>(buffer.size());
        if (c == '.') {
            ++dots;
            last_dot = length;
        } else if (c == ',') {
            ++commas;
            last_comma = length;
        } else if (!(c < 0x80 && detail::is_digit(static_cast<unsigned char>(c))) &&
                   !(length == 0 && (c == '-' || c == '+'))) {
            return std::nullopt;
        }
        buffer.push_back(static_cast<char>(c));
    }

    // the decimal separator, or -1 when there is none
    int length = static_cast<int>(buffer.size());
    int point;
    if (dots > 0 && commas > 0)
        point = last_dot > last_comma ? last_dot : last_comma;
    else if (commas == 1)
        point = length - last_comma - 1 == 3 ? -1 : last_comma; // "1,990" is a thousand
    else if (dots == 1)
        point = last_dot;
    else
        point = -1; // "1,000,000", "1.000.000"

    std::string written;
    written.reserve(buffer.size());
    for (int i = 0; i < length; ++i) {
        char c = buffer[static_cast<std::size_t>(i)];
        if (c == '.' || c == ',') {
            if (i != point) continue;
            c = '.';
        }
        written.push_back(c);
    }
    return Decimal::parse(written);
}

std::optional<Decimal> number_of(const JsonValue& value) {
    switch (value.kind()) {
    case JsonValue::Kind::Number: return value.decimal();
    case JsonValue::Kind::String: return parse_number(text_of(value));
    case JsonValue::Kind::Array:
        for (const JsonValue& item : value.items())
            if (auto first = number_of(item)) return first;
        return std::nullopt;
    case JsonValue::Kind::Object: {
        const JsonValue* inner = value.find("@value");
        return inner && !inner->is_object() ? number_of(*inner) : std::nullopt;
    }
    default: return std::nullopt;
    }
}

// ----- walking the items -----

bool skipped(std::string_view name) noexcept { return name == "@context" || name == "@graph"; }

void walk(const JsonValue& element, std::size_t position, int depth, std::vector<FoundItem>& found,
          std::string_view type) {
    if (depth > max_depth) return;
    if (element.is_array()) {
        for (const JsonValue& v : element.items()) walk(v, position, depth + 1, found, type);
        return;
    }
    if (!element.is_object()) return;
    if (has_type(element, type)) found.push_back({&element, position});
    for (std::size_t i = 0; i < element.size(); ++i) {
        if (skipped(element.name(i))) continue;
        walk(element.value(i), position, depth + 1, found, type);
    }
}

void index(const JsonValue& element, std::size_t position, int depth,
           std::map<std::string, FoundItem, std::less<>>& ids) {
    if (depth > max_depth) return;
    if (element.is_array()) {
        for (const JsonValue& v : element.items()) index(v, position, depth + 1, ids);
        return;
    }
    if (!element.is_object()) return;
    if (auto id = id_of(element); id && !is_reference(element)) ids.try_emplace(std::move(*id), FoundItem{&element, position});
    for (std::size_t i = 0; i < element.size(); ++i) {
        if (skipped(element.name(i))) continue;
        index(element.value(i), position, depth + 1, ids);
    }
}

const std::vector<StructuredDataError>& no_errors() {
    static const std::vector<StructuredDataError> empty;
    return empty;
}

} // namespace

const detail::FoundItem* detail::StructuredState::find_by_id(std::string_view id) const {
    std::call_once(ids_once, [this] {
        for (const TopItem& top : tops) index(*top.value, top.position, 0, ids);
    });
    auto it = ids.find(id);
    return it == ids.end() ? nullptr : &it->second;
}

std::string_view to_string(StructuredDataSource source) noexcept {
    switch (source) {
    case StructuredDataSource::JsonLd: return "JsonLd";
    case StructuredDataSource::Microdata: return "Microdata";
    case StructuredDataSource::OpenGraph: return "OpenGraph";
    }
    return {};
}

std::string StructuredDataError::to_string() const {
    return std::string(fasthtmlparser::to_string(source)) + " at " + std::to_string(position) + ": " + message;
}

// ----- StructuredItem -----

StructuredItem::StructuredItem(std::shared_ptr<const detail::StructuredState> owner, const JsonValue* value,
                               StructuredDataSource source, std::size_t position)
    : owner_(std::move(owner)), value_(value), types_(types_of(*value)), id_(id_of(*value)), source_(source),
      position_(position) {}

StructuredItem StructuredItem::nested(const JsonValue* value) const {
    return StructuredItem(owner_, value, source_, position_);
}

StructuredItem StructuredItem::item(const JsonValue* value) const {
    if (is_reference(*value) && owner_) {
        if (auto id = id_of(*value)) {
            if (const FoundItem* target = owner_->find_by_id(*id))
                return StructuredItem(owner_, target->value, source_, target->position);
        }
    }
    return nested(value);
}

bool StructuredItem::is(std::string_view type) const {
    type = short_type(type);
    for (const std::string& t : types_)
        if (detail::equal_ordinal_ignore_case(t, type)) return true;
    return false;
}

bool StructuredItem::has(std::string_view property) const noexcept { return value_->find(property) != nullptr; }

std::optional<std::string> StructuredItem::get_string(std::string_view property) const {
    const JsonValue* value = value_->find(property);
    return value ? text_of(*value) : std::nullopt;
}

std::vector<std::string> StructuredItem::get_strings(std::string_view property) const {
    std::vector<std::string> list;
    const JsonValue* value = value_->find(property);
    if (!value) return list;
    if (!value->is_array()) {
        if (auto one = text_of(*value)) list.push_back(std::move(*one));
        return list;
    }
    for (const JsonValue& item : value->items())
        if (auto text = text_of(item)) list.push_back(std::move(*text));
    return list;
}

std::optional<Decimal> StructuredItem::get_decimal(std::string_view property) const {
    const JsonValue* value = value_->find(property);
    return value ? number_of(*value) : std::nullopt;
}

std::optional<std::string> StructuredItem::object_url(const JsonValue& value) const {
    // {"@id":"#primaryimage"}: the address of the ImageObject with that id, not the id itself
    const JsonValue* item = &value;
    if (is_reference(value) && owner_) {
        if (auto id = id_of(value)) {
            if (const FoundItem* target = owner_->find_by_id(*id)) item = target->value;
        }
    }
    for (std::string_view name : {std::string_view("url"), std::string_view("contentUrl"), std::string_view("@id")}) {
        if (const JsonValue* inner = item->find(name)) {
            if (auto found = text_of(*inner)) return found;
        }
    }
    return std::nullopt;
}

std::optional<std::string> StructuredItem::url(const JsonValue& value) const {
    std::optional<std::string> url;
    switch (value.kind()) {
    case JsonValue::Kind::String: url = text_of(value); break;
    case JsonValue::Kind::Object: url = object_url(value); break;
    case JsonValue::Kind::Array:
        for (const JsonValue& item : value.items()) {
            if (item.is_string())
                url = text_of(item);
            else if (item.is_object())
                url = object_url(item);
            if (url) break;
        }
        break;
    default: break;
    }
    if (!url || !owner_ || !owner_->base) return url;
    if (detail::is_absolute_link(*url)) return url;
    if (auto resolved = detail::resolve_relative(*url, *owner_->base)) return resolved;
    return url;
}

std::optional<std::string> StructuredItem::get_url(std::string_view property) const {
    const JsonValue* value = value_->find(property);
    return value ? url(*value) : std::nullopt;
}

std::vector<std::string> StructuredItem::get_urls(std::string_view property) const {
    std::vector<std::string> list;
    const JsonValue* value = value_->find(property);
    if (!value) return list;
    if (!value->is_array()) {
        if (auto one = url(*value)) list.push_back(std::move(*one));
        return list;
    }
    for (const JsonValue& item : value->items())
        if (auto u = url(item)) list.push_back(std::move(*u));
    return list;
}

std::optional<StructuredItem> StructuredItem::get_item(std::string_view property) const {
    const JsonValue* value = value_->find(property);
    if (!value) return std::nullopt;
    if (value->is_object()) return item(value);
    if (value->is_array())
        for (const JsonValue& v : value->items())
            if (v.is_object()) return item(&v);
    return std::nullopt;
}

std::vector<StructuredItem> StructuredItem::get_items(std::string_view property) const {
    std::vector<StructuredItem> list;
    const JsonValue* value = value_->find(property);
    if (!value) return list;
    if (value->is_object()) {
        list.push_back(item(value));
    } else if (value->is_array()) {
        for (const JsonValue& v : value->items())
            if (v.is_object()) list.push_back(item(&v));
    }
    return list;
}

std::string StructuredItem::to_string() const {
    std::string out;
    if (types_.empty()) {
        out = "(no type)";
    } else {
        for (std::size_t i = 0; i < types_.size(); ++i) {
            if (i) out += ", ";
            out += types_[i];
        }
    }
    if (id_) out += " " + *id_;
    return out;
}

// ----- StructuredData -----

StructuredData::StructuredData() = default;

const std::vector<StructuredItem>& StructuredData::items() const noexcept { return items_; }

const std::vector<StructuredDataError>& StructuredData::errors() const noexcept {
    return state_ ? state_->errors : no_errors();
}

std::vector<StructuredItem> StructuredData::find_all(std::string_view type) const {
    std::vector<StructuredItem> list;
    if (!state_) return list;
    type = short_type(type);
    std::vector<FoundItem> found;
    for (const detail::TopItem& top : state_->tops) walk(*top.value, top.position, 0, found, type);
    list.reserve(found.size());
    for (const FoundItem& f : found) list.push_back(StructuredItem(state_, f.value, StructuredDataSource::JsonLd, f.position));
    return list;
}

std::optional<StructuredItem> StructuredData::find(std::string_view type) const {
    if (!state_) return std::nullopt;
    type = short_type(type);
    std::vector<FoundItem> found;
    for (const detail::TopItem& top : state_->tops) {
        walk(*top.value, top.position, 0, found, type);
        if (!found.empty()) return StructuredItem(state_, found[0].value, StructuredDataSource::JsonLd, found[0].position);
    }
    return std::nullopt;
}

std::optional<StructuredItem> StructuredData::find_by_id(std::string_view id) const {
    if (!state_) return std::nullopt;
    const FoundItem* found = state_->find_by_id(id);
    if (!found) return std::nullopt;
    return StructuredItem(state_, found->value, StructuredDataSource::JsonLd, found->position);
}

StructuredData::StructuredData(std::shared_ptr<detail::StructuredState> state) : state_(std::move(state)) {
    items_.reserve(state_->tops.size());
    for (const detail::TopItem& top : state_->tops)
        items_.push_back(StructuredItem(state_, top.value, StructuredDataSource::JsonLd, top.position));
}

StructuredData Document::json_ld() const {
    const detail::DocumentData& d = *d_;
    auto state = std::make_shared<detail::StructuredState>();
    state->base = d.base;
    const int script = Tag::SCRIPT.index();
    std::string error;
    for (std::size_t i = 0; i < d.nodes.size(); ++i) {
        const detail::NodeData& node = d.nodes[i];
        if (node.key != script || node.inner_start <= 0 || node.inner_end < node.inner_start) continue;
        if (!is_json_ld(d.at(i).attr(attr::TYPE))) continue;

        std::string_view text = clean(d.source.substr(static_cast<std::size_t>(node.inner_start),
                                                      static_cast<std::size_t>(node.inner_end - node.inner_start + 1)));
        if (text.empty()) continue;

        std::vector<JsonValue> values = read_values(text, error);
        std::size_t position = static_cast<std::size_t>(node.start);
        if (!error.empty()) state->errors.push_back({StructuredDataSource::JsonLd, position, error});
        for (JsonValue& value : values) {
            state->values.push_back(std::move(value));
            add(state->values.back(), position, state->tops, 0);
        }
    }
    if (state->tops.empty() && state->errors.empty()) return StructuredData();
    return StructuredData(std::move(state));
}

StructuredData json_ld(std::string_view html, std::string_view url) {
    if (html.empty()) return StructuredData();
    return Document::parse_view(html, url).json_ld();
}

} // namespace fasthtmlparser
