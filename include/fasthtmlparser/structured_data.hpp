// The structured data of a page (schema.org): the items of its JSON-LD blocks, as Document::json_ld reads them.
#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "json.hpp"

namespace fasthtmlparser {

namespace detail {
struct StructuredState;
}

/// Where on the page a StructuredItem was written. Every source gives its items in one form, that of JSON-LD (see
/// StructuredItem::value), so code that reads them does not depend on the source. This version reads JSON-LD;
/// microdata and Open Graph come later with calls of their own, and json_ld() keeps giving JSON-LD only.
enum class StructuredDataSource {
    /// A <script type="application/ld+json"> block.
    JsonLd,
    /// Microdata: itemscope, itemtype and itemprop attributes. Not read yet.
    Microdata,
    /// Open Graph and the like: <meta property="og:..."> tags. Not read yet.
    OpenGraph,
};

/// "JsonLd", "Microdata" or "OpenGraph".
std::string_view to_string(StructuredDataSource source) noexcept;

/// A block of structured data that could not be read, even after the usual mistakes of sites were put right.
struct StructuredDataError {
    /// The kind of the block.
    StructuredDataSource source = StructuredDataSource::JsonLd;
    /// Where the block starts in the page: the byte offset of its "<script".
    std::size_t position = 0;
    /// What is wrong, as the JSON reader said it.
    std::string message;

    /// "JsonLd at 120: ...".
    std::string to_string() const;
};

/// One item of the structured data of a page: a product, an offer, a breadcrumb list, an article, a person... with
/// its properties as the page wrote them.
///
/// value() is the item in the form of JSON-LD, whatever the source: an object with "@type", maybe "@id", and its
/// properties, where an item inside it is an object and a property given more than once is an array.
///
/// Sites write the same thing in different ways: a price as 1990 or "1990", one image as a string and several as an
/// array, a brand as "Apple" or {"@type":"Brand","name":"Apple"}. The get_ functions take each of these: a number and
/// a string give the same get_string and get_decimal, an array gives its first value, and get_items follows an
/// {"@id":...} reference to the item with that id. Read through them rather than through value().
///
/// A small handle: it keeps the data it was read from alive (the document is not needed any more).
class StructuredItem {
public:
    /// The types ("@type") without the schema.org prefix: "https://schema.org/Product" gives "Product". Empty when
    /// the item has none. A type of another vocabulary is kept whole.
    const std::vector<std::string>& types() const noexcept { return types_; }
    /// The "@id" as it is written (often an address or "#product"), trimmed; none when there is none.
    const std::optional<std::string>& id() const noexcept { return id_; }
    /// Where the item was written.
    StructuredDataSource source() const noexcept { return source_; }
    /// Where its block starts in the page: the byte offset of its "<script". An item inside another one has the
    /// position of that one.
    std::size_t position() const noexcept { return position_; }
    /// The item as a JSON object, in the form of JSON-LD.
    const JsonValue& value() const noexcept { return *value_; }

    /// Whether the item is of the type, compared without the schema.org prefix and the case. Only the type itself: a
    /// NewsArticle is not an Article here.
    bool is(std::string_view type) const;
    /// Whether the item has the property, whatever its value.
    bool has(std::string_view property) const noexcept;

    /// The value of the property as text: a string trimmed and with HTML entities decoded (sites put &amp;amp; and
    /// &amp;nbsp; into JSON), a number as it is written, true or false; the first one of an array; the "@value" of a
    /// value object. None when the property is missing, empty or an item.
    std::optional<std::string> get_string(std::string_view property) const;
    /// Every value of the property as text (see get_string): one for a single value, those of an array, none when
    /// missing.
    std::vector<std::string> get_strings(std::string_view property) const;
    /// The value of the property as a number: a JSON number, or a string such as "1990", "1 990,50" or "1,990.50"
    /// (spaces and the thousands separator are dropped). The first one of an array. None when the property is missing
    /// or is not a number.
    std::optional<Decimal> get_decimal(std::string_view property) const;
    /// The value of the property as an address, made absolute against the address of the page when it has one: a
    /// string, or the "url", "contentUrl" or "@id" of an item (an ImageObject; a reference is followed). The first
    /// one of an array. None when missing.
    std::optional<std::string> get_url(std::string_view property) const;
    /// Every address of the property (see get_url), such as all the images of a product.
    std::vector<std::string> get_urls(std::string_view property) const;
    /// The first item of the property (see get_items); none when there is none.
    std::optional<StructuredItem> get_item(std::string_view property) const;
    /// The items of the property: one for an object, those of an array. A reference ({"@id":"#offer"}) gives the
    /// item with that id on the page when there is one. Strings and numbers are not items: read them with
    /// get_string.
    std::vector<StructuredItem> get_items(std::string_view property) const;

    /// The types and the id: "Product, Thing #p1", "(no type)".
    std::string to_string() const;

    /// The same item of the same data.
    friend bool operator==(const StructuredItem& a, const StructuredItem& b) noexcept {
        return a.value_ == b.value_;
    }

private:
    friend class StructuredData;
    friend struct detail::StructuredState;
    StructuredItem(std::shared_ptr<const detail::StructuredState> owner, const JsonValue* value,
                   StructuredDataSource source, std::size_t position);
    StructuredItem nested(const JsonValue* value) const;
    StructuredItem item(const JsonValue* value) const;
    std::optional<std::string> url(const JsonValue& value) const;
    std::optional<std::string> object_url(const JsonValue& value) const;

    std::shared_ptr<const detail::StructuredState> owner_;
    const JsonValue* value_;
    std::vector<std::string> types_;
    std::optional<std::string> id_;
    StructuredDataSource source_;
    std::size_t position_;
};

/// The structured data of a page (schema.org and the like): the items it describes, such as a product with its
/// offers, a breadcrumb list, an article or an organization, as Document::json_ld read them.
///
/// items() are the items at the top of the blocks: an array and a "@graph" are opened, so a page with
/// {"@graph":[{"@type":"WebPage"},{"@type":"Product"}]} gives two items. The items inside them (the offers of a
/// product, its brand) are read with StructuredItem::get_items or found anywhere with find_all.
///
/// A block that is not JSON even after the usual mistakes are put right (raw line breaks and \' in strings,
/// trailing commas and semicolons, comments, CDATA, several objects one after another, the whole block escaped as
/// HTML) is left out and named in errors(); nothing is thrown.
///
///     auto data = fhp::Document::parse(html, url).json_ld();
///     if (auto product = data.find("Product")) {
///         auto offer = product->get_item("offers");
///         auto price = offer ? offer->get_decimal("price") : std::nullopt;
///     }
///
/// A StructuredData and its items can be copied cheaply, read from any number of threads at once, and outlive the
/// document.
class StructuredData {
public:
    /// No items and no errors.
    StructuredData();

    /// The items at the top of the blocks, in the order of the page.
    const std::vector<StructuredItem>& items() const noexcept;
    /// The blocks that could not be read.
    const std::vector<StructuredDataError>& errors() const noexcept;

    /// Every item of the type, at the top or inside another one (a Product in the mainEntity of a WebPage, the Offer
    /// items of a product), in the order of the page. The type is compared without the schema.org prefix and the
    /// case: "product" finds "https://schema.org/Product", but not "ProductGroup".
    std::vector<StructuredItem> find_all(std::string_view type) const;
    /// The first item of the type, at the top or inside another one; none when there is none. See find_all.
    std::optional<StructuredItem> find(std::string_view type) const;
    /// The item with this "@id", at the top or inside another one, as it is written (no address is made absolute).
    /// A reference (an object with only "@id") does not count. None when there is none.
    std::optional<StructuredItem> find_by_id(std::string_view id) const;

private:
    friend class Document;
    explicit StructuredData(std::shared_ptr<detail::StructuredState> state);
    std::shared_ptr<const detail::StructuredState> state_;
    std::vector<StructuredItem> items_;
};

/// The JSON-LD of an HTML page (see Document::json_ld), parsed on the way; with a page URL get_url gives absolute
/// addresses. Empty for "".
StructuredData json_ld(std::string_view html, std::string_view url = {});

} // namespace fasthtmlparser
