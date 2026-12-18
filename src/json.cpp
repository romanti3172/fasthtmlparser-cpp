// JsonValue and Decimal: a JSON reader that accepts and rejects what System.Text.Json does with the options of the
// JSON-LD reader of z3l.FastHtmlParser, and decimal numbers read and written as .NET's System.Decimal.

#include "fasthtmlparser/json.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

#include "chars.hpp"
#include "json_reader.hpp"

namespace fasthtmlparser {

struct DecimalAccess {
    static Decimal make(std::uint64_t low64, std::uint32_t high, bool negative, int scale) noexcept {
        Decimal d;
        d.lo_ = static_cast<std::uint32_t>(low64);
        d.mid_ = static_cast<std::uint32_t>(low64 >> 32);
        d.hi_ = high;
        d.negative_ = negative;
        d.scale_ = static_cast<std::uint8_t>(scale);
        return d;
    }
};

struct JsonAccess {
    static JsonValue& init(JsonValue& v, JsonValue::Kind kind) {
        v.kind_ = kind;
        return v;
    }
    static std::string& text(JsonValue& v) { return v.text_; }
    static std::vector<JsonValue>& items(JsonValue& v) { return v.items_; }
    static std::vector<std::string>& names(JsonValue& v) { return v.names_; }
};

namespace {

// ----- decimal numbers -----

/// The digits of a number as .NET's NumberBuffer keeps them for a decimal: the significant digits (30 at most), the
/// position of the point (scale: the number is 0.digits * 10^scale), the sign and whether digits past the 30 kept
/// ones were not all zero.
struct NumberBuffer {
    static constexpr int max_digits = 30; // DecimalNumberBufferLength (29 + 1 + 1) - 1
    char digits[max_digits + 1] = {};
    int count = 0;
    int scale = 0;
    bool negative = false;
    bool non_zero_tail = false;

    char at(int i) const noexcept { return i < count ? digits[i] : '\0'; }
};

/// .NET's Number.TryNumberToDecimal: the digits as a 96-bit integer and a scale, rounded half to even; false when the
/// number does not fit.
bool number_to_decimal(const NumberBuffer& number, Decimal& value) noexcept {
    constexpr int precision = 29;
    int p = 0;
    int e = number.scale;
    bool sign = number.negative;
    unsigned c = static_cast<unsigned char>(number.at(p));
    if (c == 0) {
        // .NET's Math.Clamp(-e, 0, 28) in unchecked int: -int.MinValue is int.MinValue, which gives 0
        int scale = e == INT32_MIN || -e < 0 ? 0 : (-e > 28 ? 28 : -e);
        value = DecimalAccess::make(0, 0, sign, scale);
        return true;
    }
    if (e > precision) return false;

    std::uint64_t low64 = 0;
    while (e > -28) {
        --e;
        low64 *= 10;
        low64 += c - '0';
        c = static_cast<unsigned char>(number.at(++p));
        if (low64 >= UINT64_MAX / 10) break;
        if (c == 0) {
            while (e > 0) {
                --e;
                low64 *= 10;
                if (low64 >= UINT64_MAX / 10) break;
            }
            break;
        }
    }

    std::uint32_t high = 0;
    while ((e > 0 || (c != 0 && e > -28)) &&
           (high < UINT32_MAX / 10 ||
            (high == UINT32_MAX / 10 &&
             (low64 < 0x9999999999999999ull || (low64 == 0x9999999999999999ull && c <= '5'))))) {
        std::uint64_t tmp_low = static_cast<std::uint64_t>(static_cast<std::uint32_t>(low64)) * 10u;
        std::uint64_t tmp64 = static_cast<std::uint64_t>(static_cast<std::uint32_t>(low64 >> 32)) * 10u + (tmp_low >> 32);
        low64 = static_cast<std::uint32_t>(tmp_low) + (tmp64 << 32);
        high = static_cast<std::uint32_t>(tmp64 >> 32) + high * 10;
        if (c != 0) {
            c -= '0';
            low64 += c;
            if (low64 < c) ++high;
            c = static_cast<unsigned char>(number.at(++p));
        }
        --e;
    }

    if (c >= '5') {
        bool round = true;
        if (c == '5' && (low64 & 1) == 0) {
            c = static_cast<unsigned char>(number.at(++p));
            bool zero_tail = !number.non_zero_tail;
            while (c != 0 && zero_tail) {
                zero_tail = zero_tail && c == '0';
                c = static_cast<unsigned char>(number.at(++p));
            }
            if (zero_tail) round = false;
        }
        if (round && ++low64 == 0 && ++high == 0) {
            low64 = 0x999999999999999Aull;
            high = UINT32_MAX / 10;
            ++e;
        }
    }

    if (e > 0) return false;
    if (e <= -precision)
        value = DecimalAccess::make(0, 0, sign, precision - 1);
    else
        value = DecimalAccess::make(low64, high, sign, -e);
    return true;
}

bool is_json_number(std::string_view s) noexcept {
    std::size_t i = 0, n = s.size();
    if (i < n && s[i] == '-') ++i;
    if (i >= n) return false;
    if (s[i] == '0') {
        ++i;
    } else if (s[i] >= '1' && s[i] <= '9') {
        while (i < n && detail::is_digit(static_cast<unsigned char>(s[i]))) ++i;
    } else {
        return false;
    }
    if (i < n && s[i] == '.') {
        ++i;
        if (i >= n || !detail::is_digit(static_cast<unsigned char>(s[i]))) return false;
        while (i < n && detail::is_digit(static_cast<unsigned char>(s[i]))) ++i;
    }
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        ++i;
        if (i < n && (s[i] == '+' || s[i] == '-')) ++i;
        if (i >= n || !detail::is_digit(static_cast<unsigned char>(s[i]))) return false;
        while (i < n && detail::is_digit(static_cast<unsigned char>(s[i]))) ++i;
    }
    return i == n;
}

/// .NET's Utf8Parser.TryParseNumber for a decimal (what JsonElement.TryGetDecimal reads a number with), on a JSON
/// number; false when the exponent does not fit.
bool utf8_parse_number(std::string_view s, NumberBuffer& number) noexcept {
    constexpr int max = NumberBuffer::max_digits;
    std::size_t i = 0, n = s.size();
    if (s[i] == '-') {
        number.negative = true;
        ++i;
    }
    std::size_t start_before_point = i;
    while (i < n && s[i] == '0') ++i; // leading zeros
    if (i == n) return true;
    std::size_t start_non_leading = i;
    int digit_count = 0;
    unsigned non_zero_tail = 0;
    while (i < n && detail::is_digit(static_cast<unsigned char>(s[i]))) {
        ++digit_count;
        if (digit_count >= max) non_zero_tail |= static_cast<unsigned>(s[i] - '0');
        ++i;
    }
    number.non_zero_tail = non_zero_tail != 0;
    std::size_t digits_before_point = i - start_before_point;
    int non_leading_before_point = static_cast<int>(i - start_non_leading);
    int copy = non_leading_before_point < max ? non_leading_before_point : max;
    std::memcpy(number.digits, s.data() + start_non_leading, static_cast<std::size_t>(copy));
    number.count = copy;
    number.scale = non_leading_before_point;
    if (i == n) return true;

    std::size_t digits_after_point = 0;
    if (s[i] == '.') {
        ++i;
        std::size_t start_after_point = i;
        while (i < n && detail::is_digit(static_cast<unsigned char>(s[i]))) {
            ++digit_count;
            if (digit_count >= max) non_zero_tail |= static_cast<unsigned>(s[i] - '0');
            ++i;
        }
        number.non_zero_tail = non_zero_tail != 0;
        digits_after_point = i - start_after_point;
        std::size_t from = start_after_point;
        if (number.count == 0) {
            // no digit kept yet: the zeros after the point are leading zeros too
            while (from < i && s[from] == '0') {
                --number.scale;
                ++from;
            }
        }
        int left = static_cast<int>(i - from);
        int room = max - number.count;
        int take = left < room ? left : room;
        std::memcpy(number.digits + number.count, s.data() + from, static_cast<std::size_t>(take));
        number.count += take;
        if (i == n) return digits_before_point != 0 || digits_after_point != 0;
    }
    if (digits_before_point == 0 && digits_after_point == 0) return false;
    if (s[i] != 'e' && s[i] != 'E') return i == n;

    ++i;
    bool negative_exponent = false;
    if (i < n && (s[i] == '-' || s[i] == '+')) {
        negative_exponent = s[i] == '-';
        ++i;
    }
    // an exponent past the range pins the scale at its end: a number then does not fit or is 0, a zero stays 0
    // (as .NET gives them: 1e99999999999 none, 0e99999999999 0, 1e-99999999999 0.0000000000000000000000000000)
    std::int64_t exponent = 0;
    for (; i < n; ++i) {
        exponent = exponent * 10 + (s[i] - '0');
        if (exponent > UINT32_MAX) exponent = static_cast<std::int64_t>(UINT32_MAX) + 1;
    }
    std::int64_t scale = number.scale;
    scale = negative_exponent ? scale - exponent : scale + exponent;
    number.scale = scale < INT32_MIN ? INT32_MIN : scale > INT32_MAX ? INT32_MAX : static_cast<int>(scale);
    return true;
}

/// .NET's Number.TryParseNumber for a decimal with NumberStyles.AllowLeadingSign | AllowDecimalPoint and the
/// invariant culture, on the whole text.
bool string_parse_number(std::string_view s, NumberBuffer& number) noexcept {
    constexpr int max = NumberBuffer::max_digits;
    std::size_t i = 0, n = s.size();
    if (i < n && (s[i] == '+' || s[i] == '-')) {
        number.negative = s[i] == '-';
        ++i;
    }
    bool digits = false, non_zero = false, point = false;
    int dig_count = 0;
    for (; i < n; ++i) {
        char ch = s[i];
        if (detail::is_digit(static_cast<unsigned char>(ch))) {
            digits = true;
            if (ch != '0' || non_zero) {
                if (dig_count < max)
                    number.digits[dig_count] = ch;
                else if (ch != '0')
                    number.non_zero_tail = true;
                if (!point) ++number.scale;
                ++dig_count;
                non_zero = true;
            } else if (point) {
                --number.scale;
            }
        } else if (ch == '.' && !point) {
            point = true;
        } else {
            return false;
        }
    }
    number.count = dig_count < max ? dig_count : max;
    return digits;
}

void append_decimal_digits(std::string& out, std::uint32_t lo, std::uint32_t mid, std::uint32_t hi) {
    // repeated division of the 96-bit integer by 10^9
    char buffer[40];
    int len = 0;
    std::uint32_t parts[3] = {hi, mid, lo};
    for (;;) {
        std::uint64_t rem = 0;
        for (std::uint32_t& part : parts) {
            std::uint64_t cur = (rem << 32) | part;
            part = static_cast<std::uint32_t>(cur / 1000000000u);
            rem = cur % 1000000000u;
        }
        bool zero = (parts[0] | parts[1] | parts[2]) == 0;
        std::uint32_t chunk = static_cast<std::uint32_t>(rem);
        for (int k = 0; k < 9 && (!zero || chunk != 0); ++k) {
            buffer[len++] = static_cast<char>('0' + chunk % 10);
            chunk /= 10;
        }
        if (zero) break;
    }
    if (len == 0) buffer[len++] = '0';
    while (len > 0) out.push_back(buffer[--len]);
}

// ----- the reader -----

/// The size of the valid UTF-8 sequence at s[i], 0 when it is not one; subpart: the bytes .NET replaces with one
/// U+FFFD (the lead byte and the continuation bytes that could still belong to it).
std::size_t utf8_sequence(std::string_view s, std::size_t i, std::size_t& subpart) noexcept {
    auto byte = [&](std::size_t k) { return k < s.size() ? static_cast<unsigned char>(s[k]) : 0u; };
    unsigned b0 = byte(i);
    subpart = 1;
    if (b0 < 0x80) return 1;
    std::size_t need;
    unsigned lo = 0x80, hi = 0xBF;
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        need = 1;
    } else if (b0 >= 0xE0 && b0 <= 0xEF) {
        need = 2;
        if (b0 == 0xE0) lo = 0xA0;
        if (b0 == 0xED) hi = 0x9F;
    } else if (b0 >= 0xF0 && b0 <= 0xF4) {
        need = 3;
        if (b0 == 0xF0) lo = 0x90;
        if (b0 == 0xF4) hi = 0x8F;
    } else {
        return 0;
    }
    for (std::size_t k = 1; k <= need; ++k) {
        unsigned b = byte(i + k);
        if (i + k >= s.size() || b < lo || b > hi) return 0;
        ++subpart;
        lo = 0x80;
        hi = 0xBF;
    }
    return need + 1;
}

/// The text with every broken UTF-8 sequence made U+FFFD, as .NET reads such bytes into a string; empty when the text
/// is valid UTF-8 (the usual case: nothing is copied).
std::string fix_utf8(std::string_view s) {
    std::size_t i = 0, subpart;
    while (i < s.size()) {
        if (static_cast<unsigned char>(s[i]) < 0x80) {
            ++i;
            continue;
        }
        std::size_t len = utf8_sequence(s, i, subpart);
        if (len == 0) break;
        i += len;
    }
    if (i == s.size()) return {};
    std::string out(s.substr(0, i));
    while (i < s.size()) {
        std::size_t len = utf8_sequence(s, i, subpart);
        if (len == 0) {
            out += "\xEF\xBF\xBD";
            i += subpart;
        } else {
            out.append(s.substr(i, len));
            i += len;
        }
    }
    return out;
}

class Reader {
public:
    explicit Reader(std::string_view s) noexcept : s_(s) {}

    std::string_view s_;
    std::size_t i_ = 0;
    std::string error;

    static constexpr int max_depth = 64;

    bool fail(std::string message) {
        error = std::move(message) + " (at byte " + std::to_string(i_) + ")";
        return false;
    }

    std::string shown(std::size_t at) const {
        if (at >= s_.size()) return "the end";
        unsigned char c = static_cast<unsigned char>(s_[at]);
        if (c >= 0x20 && c < 0x7F) return std::string("'") + static_cast<char>(c) + "'";
        char hex[8];
        std::snprintf(hex, sizeof hex, "0x%02X", c);
        return hex;
    }

    /// Skips whitespace (space, tab, CR, LF only) and, when comments is set, comments.
    bool skip(bool comments = true) {
        for (;;) {
            while (i_ < s_.size()) {
                char c = s_[i_];
                if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
                ++i_;
            }
            if (!comments || i_ >= s_.size() || s_[i_] != '/') return true;
            if (!comment()) return false;
        }
    }

    bool comment() {
        std::size_t start = i_;
        if (i_ + 1 >= s_.size()) return fail("'/' is an invalid start of a value");
        char kind = s_[i_ + 1];
        if (kind == '*') {
            std::size_t end = s_.find("*/", i_ + 2);
            if (end == std::string_view::npos) {
                i_ = s_.size();
                return fail("Expected end of comment, but instead reached end of data");
            }
            i_ = end + 2;
            return true;
        }
        if (kind == '/') {
            i_ += 2;
            while (i_ < s_.size()) {
                char c = s_[i_];
                if (c == '\n' || c == '\r') break;
                // U+2028 and U+2029 may not stand in a line comment
                if (c == '\xE2' && i_ + 2 < s_.size() && s_[i_ + 1] == '\x80' &&
                    (s_[i_ + 2] == '\xA8' || s_[i_ + 2] == '\xA9'))
                    return fail("Found invalid line or paragraph separator character while reading a comment");
                ++i_;
            }
            return true;
        }
        i_ = start + 1;
        return fail("Unexpected character " + shown(i_) + " after '/'");
    }

    bool value(JsonValue& out, int depth) {
        if (i_ >= s_.size()) return fail("Expected a value, but instead reached end of data");
        char c = s_[i_];
        switch (c) {
        case '{': return object(out, depth + 1);
        case '[': return array(out, depth + 1);
        case '"':
            JsonAccess::init(out, JsonValue::Kind::String);
            return string(JsonAccess::text(out));
        case 't': return literal(out, "true", JsonValue::Kind::True);
        case 'f': return literal(out, "false", JsonValue::Kind::False);
        case 'n': return literal(out, "null", JsonValue::Kind::Null);
        default:
            if (c == '-' || detail::is_digit(static_cast<unsigned char>(c))) return number(out);
            return fail(shown(i_) + " is an invalid start of a value");
        }
    }

    bool literal(JsonValue& out, std::string_view word, JsonValue::Kind kind) {
        if (s_.substr(i_, word.size()) != word)
            return fail("Invalid JSON literal: expected '" + std::string(word) + "'");
        i_ += word.size();
        JsonAccess::init(out, kind);
        return true;
    }

    bool number(JsonValue& out) {
        std::size_t start = i_, n = s_.size();
        auto digit = [&](std::size_t k) { return k < n && detail::is_digit(static_cast<unsigned char>(s_[k])); };
        if (s_[i_] == '-') ++i_;
        if (!digit(i_)) return fail("Expected a digit after '-'");
        if (s_[i_] == '0') {
            ++i_;
            if (digit(i_)) return fail("Invalid leading zero before " + shown(i_));
        } else {
            while (digit(i_)) ++i_;
        }
        if (i_ < n && s_[i_] == '.') {
            ++i_;
            if (!digit(i_)) return fail("Expected a digit after the decimal point");
            while (digit(i_)) ++i_;
        }
        if (i_ < n && (s_[i_] == 'e' || s_[i_] == 'E')) {
            ++i_;
            if (i_ < n && (s_[i_] == '+' || s_[i_] == '-')) ++i_;
            if (!digit(i_)) return fail("Expected a digit in the exponent");
            while (digit(i_)) ++i_;
        }
        if (i_ < n) {
            char c = s_[i_];
            if (c != ',' && c != '}' && c != ']' && c != ' ' && c != '\n' && c != '\r' && c != '\t' && c != '/')
                return fail(shown(i_) + " is an invalid end of a number. Expected a delimiter");
        }
        JsonAccess::init(out, JsonValue::Kind::Number);
        JsonAccess::text(out).assign(s_.substr(start, i_ - start));
        return true;
    }

    static int hex(char c) noexcept {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool hex4(std::size_t at, unsigned& value) const noexcept {
        if (at + 4 > s_.size()) return false;
        value = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            int h = hex(s_[at + k]);
            if (h < 0) return false;
            value = value * 16 + static_cast<unsigned>(h);
        }
        return true;
    }

    /// A string; s_[i_] is the opening quote.
    bool string(std::string& out) {
        ++i_;
        std::size_t n = s_.size();
        std::size_t run = i_;
        for (;;) {
            while (i_ < n) {
                unsigned char c = static_cast<unsigned char>(s_[i_]);
                if (c == '"' || c == '\\' || c < 0x20) break;
                ++i_;
            }
            out.append(s_.substr(run, i_ - run));
            if (i_ >= n) return fail("Expected end of string, but instead reached end of data");
            char c = s_[i_];
            if (c == '"') {
                ++i_;
                return true;
            }
            if (c != '\\') return fail("A control character (" + shown(i_) + ") is not allowed in a string");
            if (i_ + 1 >= n) {
                i_ = n;
                return fail("Expected end of string, but instead reached end of data");
            }
            char e = s_[i_ + 1];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned u;
                if (!hex4(i_ + 2, u)) {
                    ++i_;
                    return fail("Invalid hex digits in a \\u escape");
                }
                i_ += 6;
                char32_t cp = u;
                if (u >= 0xD800 && u <= 0xDBFF) {
                    unsigned low;
                    if (i_ + 1 < n && s_[i_] == '\\' && s_[i_ + 1] == 'u' && hex4(i_ + 2, low) && low >= 0xDC00 &&
                        low <= 0xDFFF) {
                        cp = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
                        i_ += 6;
                    } else {
                        cp = 0xFFFD; // .NET reads the string as an error: GetString throws
                    }
                } else if (u >= 0xDC00 && u <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                detail::append_utf8(out, cp);
                run = i_;
                continue;
            }
            default:
                ++i_;
                return fail(shown(i_) + " is an invalid escapable character within a string");
            }
            i_ += 2;
            run = i_;
        }
    }

    bool array(JsonValue& out, int depth) {
        if (depth > max_depth) return fail("The maximum depth of 64 is exceeded");
        JsonAccess::init(out, JsonValue::Kind::Array);
        auto& items = JsonAccess::items(out);
        ++i_;
        if (!skip()) return false;
        if (i_ < s_.size() && s_[i_] == ']') {
            ++i_;
            return true;
        }
        for (;;) {
            items.emplace_back();
            if (!value(items.back(), depth)) return false;
            if (!skip()) return false;
            if (i_ >= s_.size()) return fail("Expected ',' or ']', but instead reached end of data");
            char c = s_[i_];
            if (c == ']') {
                ++i_;
                return true;
            }
            if (c != ',') return fail(shown(i_) + " is invalid after a value. Expected either ',', '}', or ']'");
            ++i_;
            if (!skip()) return false;
            if (i_ < s_.size() && s_[i_] == ']') { // a trailing comma
                ++i_;
                return true;
            }
        }
    }

    bool object(JsonValue& out, int depth) {
        if (depth > max_depth) return fail("The maximum depth of 64 is exceeded");
        JsonAccess::init(out, JsonValue::Kind::Object);
        auto& names = JsonAccess::names(out);
        auto& values = JsonAccess::items(out);
        ++i_;
        if (!skip()) return false;
        if (i_ < s_.size() && s_[i_] == '}') {
            ++i_;
            return true;
        }
        for (;;) {
            if (i_ >= s_.size()) return fail("Expected a property name, but instead reached end of data");
            if (s_[i_] != '"') return fail(shown(i_) + " is an invalid start of a property name. Expected a '\"'");
            names.emplace_back();
            if (!string(names.back())) return false;
            if (!skip(false)) return false; // no comment between the name and the ':'
            if (i_ >= s_.size()) return fail("Expected ':', but instead reached end of data");
            if (s_[i_] != ':') return fail(shown(i_) + " is invalid after a property name. Expected a ':'");
            ++i_;
            if (!skip()) return false;
            values.emplace_back();
            if (!value(values.back(), depth)) return false;
            if (!skip()) return false;
            if (i_ >= s_.size()) return fail("Expected ',' or '}', but instead reached end of data");
            char c = s_[i_];
            if (c == '}') {
                ++i_;
                return true;
            }
            if (c != ',') return fail(shown(i_) + " is invalid after a value. Expected either ',', '}', or ']'");
            ++i_;
            if (!skip()) return false;
            if (i_ < s_.size() && s_[i_] == '}') { // a trailing comma
                ++i_;
                return true;
            }
        }
    }
};

void write_string(std::string& out, std::string_view s) {
    out.push_back('"');
    std::size_t run = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x20 && c != '"' && c != '\\') continue;
        out.append(s.substr(run, i - run));
        run = i + 1;
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        default: {
            char hex[8];
            std::snprintf(hex, sizeof hex, "\\u%04x", c);
            out += hex;
        }
        }
    }
    out.append(s.substr(run));
    out.push_back('"');
}

} // namespace

// ----- Decimal -----

std::optional<Decimal> Decimal::from_json(std::string_view number) noexcept {
    if (!is_json_number(number)) return std::nullopt;
    NumberBuffer buffer;
    Decimal d;
    if (!utf8_parse_number(number, buffer) || !number_to_decimal(buffer, d)) return std::nullopt;
    return d;
}

std::optional<Decimal> Decimal::parse(std::string_view text) noexcept {
    NumberBuffer buffer;
    Decimal d;
    if (!string_parse_number(text, buffer) || !number_to_decimal(buffer, d)) return std::nullopt;
    return d;
}

std::string Decimal::to_string() const {
    std::string digits;
    append_decimal_digits(digits, lo_, mid_, hi_);
    std::string out;
    if (negative_ && !is_zero()) out.push_back('-');
    std::size_t scale = scale_;
    if (scale == 0) return out + digits;
    if (digits.size() <= scale) {
        out += "0.";
        out.append(scale - digits.size(), '0');
        return out + digits;
    }
    out.append(digits, 0, digits.size() - scale);
    out.push_back('.');
    out.append(digits, digits.size() - scale, std::string::npos);
    return out;
}

double Decimal::to_double() const noexcept {
    double v = static_cast<double>(hi_) * 18446744073709551616.0 +
               static_cast<double>((static_cast<std::uint64_t>(mid_) << 32) | lo_);
    // dividing by an exact power of ten (up to 1e22) rounds once
    int scale = scale_;
    while (scale > 22) {
        v /= 1e22;
        scale -= 22;
    }
    static constexpr double powers[] = {1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                                        1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
    v /= powers[scale];
    return negative_ ? -v : v;
}

bool operator==(const Decimal& a, const Decimal& b) noexcept {
    if (a.is_zero() || b.is_zero()) return a.is_zero() && b.is_zero();
    if (a.negative_ != b.negative_) return false;
    // compare the digits with the points lined up: the one with the smaller scale times 10^(difference)
    const Decimal& small = a.scale_ <= b.scale_ ? a : b;
    const Decimal& large = a.scale_ <= b.scale_ ? b : a;
    std::uint32_t x[4] = {small.lo_, small.mid_, small.hi_, 0};
    for (int k = small.scale_; k < large.scale_; ++k) {
        std::uint64_t carry = 0;
        for (std::uint32_t& part : x) {
            std::uint64_t cur = static_cast<std::uint64_t>(part) * 10u + carry;
            part = static_cast<std::uint32_t>(cur);
            carry = cur >> 32;
        }
        if (x[3] != 0) return false;
    }
    return x[0] == large.lo_ && x[1] == large.mid_ && x[2] == large.hi_ && x[3] == 0;
}

// ----- JsonValue -----

JsonValue JsonValue::array(std::vector<JsonValue> items) {
    JsonValue v(Kind::Array);
    v.items_ = std::move(items);
    return v;
}

JsonValue JsonValue::object() { return JsonValue(Kind::Object); }

std::optional<Decimal> JsonValue::decimal() const noexcept {
    if (kind_ != Kind::Number) return std::nullopt;
    return Decimal::from_json(text_);
}

const JsonValue* JsonValue::find(std::string_view name) const noexcept {
    if (kind_ != Kind::Object) return nullptr;
    for (std::size_t i = names_.size(); i-- > 0;)
        if (names_[i] == name) return &items_[i];
    return nullptr;
}

void JsonValue::push_back(JsonValue item) { items_.push_back(std::move(item)); }

void JsonValue::add(std::string name, JsonValue value) {
    names_.push_back(std::move(name));
    items_.push_back(std::move(value));
}

void JsonValue::write_json(std::string& out) const {
    switch (kind_) {
    case Kind::Null: out += "null"; break;
    case Kind::True: out += "true"; break;
    case Kind::False: out += "false"; break;
    case Kind::Number: out += text_; break;
    case Kind::String: write_string(out, text_); break;
    case Kind::Array:
        out.push_back('[');
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if (i) out.push_back(',');
            items_[i].write_json(out);
        }
        out.push_back(']');
        break;
    case Kind::Object:
        out.push_back('{');
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if (i) out.push_back(',');
            write_string(out, names_[i]);
            out.push_back(':');
            items_[i].write_json(out);
        }
        out.push_back('}');
        break;
    }
}

std::string JsonValue::to_json() const {
    std::string out;
    write_json(out);
    return out;
}

bool operator==(const JsonValue& a, const JsonValue& b) noexcept {
    return a.kind_ == b.kind_ && a.text_ == b.text_ && a.names_ == b.names_ && a.items_ == b.items_;
}

std::optional<JsonValue> JsonValue::parse(std::string_view text, std::string* error) {
    std::string fixed = fix_utf8(text);
    if (!fixed.empty()) text = fixed;
    Reader reader(text);
    JsonValue v;
    if (reader.skip() && reader.value(v, 0) && reader.skip()) {
        if (reader.i_ == text.size()) return v;
        reader.fail("'" + std::string(1, text[reader.i_]) + "' is invalid after a single JSON value");
    } else if (reader.error.empty()) {
        reader.fail("Expected a value");
    }
    if (error) *error = reader.error;
    return std::nullopt;
}

namespace detail {

bool read_json_values(std::string_view text, std::vector<JsonValue>& values, std::string& error) {
    std::string fixed = fix_utf8(text);
    if (!fixed.empty()) text = fixed;
    Reader reader(text);
    if (!reader.skip()) {
        error = reader.error;
        return false;
    }
    while (reader.i_ < text.size()) {
        JsonValue v;
        if (!reader.value(v, 0)) {
            error = reader.error;
            return false;
        }
        values.push_back(std::move(v));
        if (!reader.skip()) {
            error = reader.error;
            return false;
        }
    }
    return true;
}

} // namespace detail

} // namespace fasthtmlparser
