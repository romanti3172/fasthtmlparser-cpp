// A JSON value and a decimal number: what the structured data of a page (JSON-LD) is read into. No dependencies.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fasthtmlparser {

/// A decimal number of up to 28-29 significant digits, as .NET's System.Decimal: a 96-bit integer, a sign and a scale
/// (the number of digits after the point, 0-28). The scale is kept: "1.50" is 1.50, not 1.5. Numbers are read without
/// floating point rounding.
class Decimal {
public:
    constexpr Decimal() noexcept = default;

    /// A JSON number (as System.Text.Json's GetDecimal reads it: an exponent is allowed); none when it is not one or
    /// does not fit. More than 28-29 digits are rounded half to even.
    static std::optional<Decimal> from_json(std::string_view number) noexcept;

    /// The text as .NET's decimal.TryParse reads it with NumberStyles.AllowLeadingSign | AllowDecimalPoint and the
    /// invariant culture: an optional sign, digits and one '.'; none when it is not such a number or does not fit.
    static std::optional<Decimal> parse(std::string_view text) noexcept;

    /// The number as .NET writes it (decimal.ToString(CultureInfo.InvariantCulture)): "-1990.50", "0.005"; a zero has
    /// no sign.
    std::string to_string() const;

    /// The nearest double (close enough for display; exact for the usual prices).
    double to_double() const noexcept;

    /// The digits as an integer: hi * 2^64 + mid * 2^32 + lo.
    std::uint32_t lo() const noexcept { return lo_; }
    std::uint32_t mid() const noexcept { return mid_; }
    std::uint32_t hi() const noexcept { return hi_; }
    /// The number of digits after the point (0-28).
    int scale() const noexcept { return scale_; }
    /// The sign bit (a zero may have it: it is not written).
    bool negative() const noexcept { return negative_; }
    bool is_zero() const noexcept { return (lo_ | mid_ | hi_) == 0; }

    /// The same number, whatever the scale: 1.5 == 1.50.
    friend bool operator==(const Decimal& a, const Decimal& b) noexcept;

private:
    std::uint32_t lo_ = 0, mid_ = 0, hi_ = 0;
    std::uint8_t scale_ = 0;
    bool negative_ = false;
    friend struct DecimalAccess;
};

/// A JSON value: null, true, false, a number (kept as written), a string (unescaped, UTF-8), an array or an object
/// (its members in the order of the text; a name given twice is kept twice, and find() gives the last one, as
/// System.Text.Json does).
class JsonValue {
public:
    enum class Kind : std::uint8_t { Null, False, True, Number, String, Array, Object };

    JsonValue() noexcept = default;

    static JsonValue null() { return JsonValue(); }
    static JsonValue boolean(bool b) { return JsonValue(b ? Kind::True : Kind::False); }
    /// A number as text; it is not checked.
    static JsonValue number(std::string text) { return JsonValue(Kind::Number, std::move(text)); }
    static JsonValue string(std::string text) { return JsonValue(Kind::String, std::move(text)); }
    static JsonValue array(std::vector<JsonValue> items = {});
    static JsonValue object();

    Kind kind() const noexcept { return kind_; }
    bool is_null() const noexcept { return kind_ == Kind::Null; }
    bool is_bool() const noexcept { return kind_ == Kind::True || kind_ == Kind::False; }
    bool is_number() const noexcept { return kind_ == Kind::Number; }
    bool is_string() const noexcept { return kind_ == Kind::String; }
    bool is_array() const noexcept { return kind_ == Kind::Array; }
    bool is_object() const noexcept { return kind_ == Kind::Object; }

    /// true for true; false otherwise.
    bool as_bool() const noexcept { return kind_ == Kind::True; }
    /// The text of a string (unescaped) or of a number (as written); "" for the others.
    std::string_view text() const noexcept { return text_; }
    /// A number as a decimal (as System.Text.Json's TryGetDecimal); none for the others and when it does not fit.
    std::optional<Decimal> decimal() const noexcept;

    /// The number of items of an array or members of an object; 0 for the others.
    std::size_t size() const noexcept { return items_.size(); }
    /// The items of an array, or the values of the members of an object.
    const std::vector<JsonValue>& items() const noexcept { return items_; }
    /// Item i of an array (i < size()).
    const JsonValue& operator[](std::size_t i) const noexcept { return items_[i]; }
    /// The name of member i of an object (i < size()).
    std::string_view name(std::size_t i) const noexcept { return names_[i]; }
    /// The value of member i of an object (i < size()).
    const JsonValue& value(std::size_t i) const noexcept { return items_[i]; }
    /// The value of the member with the name (the last one when it is given twice); null when there is none or this
    /// is not an object.
    const JsonValue* find(std::string_view name) const noexcept;
    bool contains(std::string_view name) const noexcept { return find(name) != nullptr; }

    /// Adds an item to an array.
    void push_back(JsonValue item);
    /// Adds a member to an object (also when the name is there already).
    void add(std::string name, JsonValue value);

    /// The value written anew as compact JSON: strings escaped as needed, numbers as they are.
    std::string to_json() const;
    void write_json(std::string& out) const;

    /// The same value: numbers compared as text, members in order.
    friend bool operator==(const JsonValue& a, const JsonValue& b) noexcept;

    /// Reads one JSON value, as System.Text.Json reads it with trailing commas allowed, comments skipped and a depth
    /// of 64 at most; none (and the reason in error) when the text is not JSON.
    static std::optional<JsonValue> parse(std::string_view text, std::string* error = nullptr);

private:
    explicit JsonValue(Kind kind, std::string text = {}) noexcept : kind_(kind), text_(std::move(text)) {}
    friend struct JsonAccess;

    Kind kind_ = Kind::Null;
    std::string text_;
    std::vector<JsonValue> items_;
    std::vector<std::string> names_; // an object: the names of the members, as items_ holds their values
};

} // namespace fasthtmlparser
