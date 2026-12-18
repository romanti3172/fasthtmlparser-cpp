// JSON-LD: conformance with z3l.FastHtmlParser (.NET) on the pages of testdata (the "jsonLd" field of
// testdata/features, written by tools/conformance/Features.cs), the tests of the .NET JsonLdTests, and the JSON reader
// and decimal numbers underneath.

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "fasthtmlparser/fasthtmlparser.hpp"
#include "test_util.hpp"

namespace fs = std::filesystem;
using namespace fasthtmlparser;
using test::Json;

namespace {

constexpr std::string_view page_url = "https://Example.com:443/catalog/page-1.html?sort=asc#top";

fs::path testdata() { return fs::path(FASTHTMLPARSER_TESTDATA); }

std::vector<fs::path> html_files(const fs::path& dir) {
    std::vector<fs::path> v;
    for (const auto& e : fs::directory_iterator(dir))
        if (e.is_regular_file() && e.path().extension() == ".html") v.push_back(e.path());
    std::sort(v.begin(), v.end());
    return v;
}

Json object(std::vector<std::string> keys, std::vector<Json> values) {
    Json j;
    j.type = Json::Type::object;
    j.keys = std::move(keys);
    j.values = std::move(values);
    return j;
}

Json optional_string(const std::optional<std::string>& s) { return s ? Json::str(*s) : Json(); }

Json strings(const std::vector<std::string>& list) {
    std::vector<Json> out;
    for (const std::string& s : list) out.push_back(Json::str(s));
    return Json::arr(std::move(out));
}

/// The value as the dump writes it: numbers as text, members in order.
Json to_json(const JsonValue& v) {
    Json j;
    switch (v.kind()) {
    case JsonValue::Kind::Null: break;
    case JsonValue::Kind::True:
    case JsonValue::Kind::False:
        j.type = Json::Type::boolean;
        j.b = v.as_bool();
        break;
    case JsonValue::Kind::Number:
        j.type = Json::Type::number;
        j.text = std::string(v.text());
        break;
    case JsonValue::Kind::String: j = Json::str(std::string(v.text())); break;
    case JsonValue::Kind::Array:
        j.type = Json::Type::array;
        for (const JsonValue& item : v.items()) j.items.push_back(to_json(item));
        break;
    case JsonValue::Kind::Object:
        j.type = Json::Type::object;
        for (std::size_t i = 0; i < v.size(); ++i) {
            j.keys.emplace_back(v.name(i));
            j.values.push_back(to_json(v.value(i)));
        }
        break;
    }
    return j;
}

Json short_item(const StructuredItem& item) {
    return object({"types", "id", "value"}, {strings(item.types()), optional_string(item.id()), to_json(item.value())});
}

Json short_items(const std::vector<StructuredItem>& items) {
    std::vector<Json> out;
    for (const StructuredItem& i : items) out.push_back(short_item(i));
    return Json::arr(std::move(out));
}

/// The items with their getters, as Features.cs writes them.
Json items_json(const StructuredData& data) {
    std::vector<Json> items;
    for (const StructuredItem& item : data.items()) {
        Json getters;
        getters.type = Json::Type::object;
        const JsonValue& v = item.value();
        for (std::size_t i = 0; i < v.size(); ++i) {
            std::string name(v.name(i));
            if (std::find(getters.keys.begin(), getters.keys.end(), name) != getters.keys.end()) continue;
            auto d = item.get_decimal(name);
            getters.keys.push_back(name);
            getters.values.push_back(object(
                {"string", "strings", "decimal", "url", "urls", "items"},
                {optional_string(item.get_string(name)), strings(item.get_strings(name)),
                 d ? Json::str(d->to_string()) : Json(), optional_string(item.get_url(name)),
                 strings(item.get_urls(name)), short_items(item.get_items(name))}));
        }
        items.push_back(object({"types", "id", "position", "value", "getters"},
                               {strings(item.types()), optional_string(item.id()),
                                Json::num(static_cast<long long>(item.position())), to_json(v), std::move(getters)}));
    }
    return Json::arr(std::move(items));
}

void collect(const JsonValue& value, std::set<std::string>& types, std::set<std::string>& ids, int depth) {
    if (depth > 64) return;
    if (value.is_array()) {
        for (const JsonValue& v : value.items()) collect(v, types, ids, depth + 1);
        return;
    }
    if (!value.is_object()) return;
    for (std::size_t i = 0; i < value.size(); ++i) {
        std::string_view name = value.name(i);
        const JsonValue& p = value.value(i);
        if (name == "@type") {
            if (p.is_string()) types.emplace(p.text());
            else if (p.is_array())
                for (const JsonValue& t : p.items())
                    if (t.is_string()) types.emplace(t.text());
        } else if (name == "@id" && p.is_string()) {
            ids.emplace(p.text());
        } else {
            collect(p, types, ids, depth + 1);
        }
    }
}

std::string where(const std::string& got, const std::string& want) {
    std::size_t i = 0;
    while (i < got.size() && i < want.size() && got[i] == want[i]) ++i;
    std::size_t from = i > 120 ? i - 120 : 0;
    return "\n  c++:  ..." + got.substr(from, 300) + "\n  .net: ..." + want.substr(from, 300);
}

struct Stats {
    std::size_t pages = 0, items = 0, getters = 0, errors = 0, find_all = 0, find_by_id = 0;
};

/// Compares JsonLd() of the page with the "jsonLd" object .NET wrote for it; the differences go to failed.
void compare(const std::string& name, const std::string& source, const Json& expected, Stats& stats,
             std::vector<std::string>& failed) {
    Document doc = Document::parse(source, page_url);
    StructuredData data = doc.json_ld();
    ++stats.pages;

    auto check = [&](const std::string& what, const Json& want, const Json& got) {
        std::string w = want.dump(), g = got.dump();
        if (w != g) failed.push_back(name + " " + what + where(g, w));
    };

    check("items", expected["items"], items_json(data));
    for (const Json& item : expected["items"].items) stats.getters += item["getters"].keys.size();
    stats.items += data.items().size();

    std::vector<Json> errors;
    for (const StructuredDataError& e : data.errors()) errors.push_back(Json::num(static_cast<long long>(e.position)));
    check("errors", expected["errors"], Json::arr(std::move(errors)));
    stats.errors += data.errors().size();

    std::set<std::string> types, ids;
    for (const StructuredItem& item : data.items()) collect(item.value(), types, ids, 0);
    // the keys of .NET are in UTF-16 order: compared by name
    const Json& find_all = expected["findAll"];
    if (find_all.keys.size() != types.size()) failed.push_back(name + " findAll: other types");
    for (std::size_t i = 0; i < find_all.keys.size(); ++i) {
        if (!types.contains(find_all.keys[i])) failed.push_back(name + " findAll: no type " + find_all.keys[i]);
        check("findAll " + find_all.keys[i], find_all.values[i], short_items(data.find_all(find_all.keys[i])));
        ++stats.find_all;
    }
    const Json& find_by_id = expected["findById"];
    if (find_by_id.keys.size() != ids.size()) failed.push_back(name + " findById: other ids");
    for (std::size_t i = 0; i < find_by_id.keys.size(); ++i) {
        if (!ids.contains(find_by_id.keys[i])) failed.push_back(name + " findById: no id " + find_by_id.keys[i]);
        auto found = data.find_by_id(find_by_id.keys[i]);
        check("findById " + find_by_id.keys[i], find_by_id.values[i], found ? short_item(*found) : Json());
        ++stats.find_by_id;
    }
}

StructuredData read(const std::string& html, std::string_view url = {}) {
    return Document::parse(html, url).json_ld();
}

std::string page(std::initializer_list<std::string> blocks) {
    std::string out = "<html><head>";
    for (const std::string& b : blocks) out += "<script type=\"application/ld+json\">" + b + "</script>";
    return out + "</head><body></body></html>";
}

std::vector<std::string> first_types(const StructuredData& data) {
    std::vector<std::string> out;
    for (const StructuredItem& i : data.items()) out.push_back(i.types().at(0));
    return out;
}

std::string dec(const std::optional<Decimal>& d) { return d ? d->to_string() : "null"; }

std::string repeat(std::string_view s, std::size_t n) {
    std::string out;
    out.reserve(s.size() * n);
    for (std::size_t i = 0; i < n; ++i) out += s;
    return out;
}

using V = std::vector<std::string>;

} // namespace

// ----- conformance -----

TEST_CASE("json-ld as .NET") {
    struct Set {
        fs::path input, expected;
    };
    std::vector<Set> sets = {
        {testdata() / "conformance" / "input", testdata() / "features" / "expected-conformance"},
        {testdata() / "features" / "input", testdata() / "features" / "expected"},
    };
    std::vector<std::string> failed;
    Stats stats;
    for (const Set& set : sets) {
        auto inputs = html_files(set.input);
        REQUIRE(!inputs.empty());
        for (const auto& input : inputs) {
            std::string name = input.stem().string();
            Json expected = test::parse_json(test::read_file((set.expected / (name + ".json")).string()));
            compare(name, test::read_file(input.string()), expected["jsonLd"], stats, failed);
        }
    }
    for (std::size_t i = 0; i < failed.size() && i < 40; ++i) MESSAGE(failed[i]);
    MESSAGE(stats.pages << " pages: " << stats.items << " items, " << stats.getters << " properties read with every getter, "
                        << stats.find_all << " find_all, " << stats.find_by_id << " find_by_id, " << stats.errors
                        << " errors; " << failed.size() << " differ");
    CHECK(stats.pages == 613);
    CHECK(failed.empty());
}

// More pages checked against .NET: FHP_JSONLD_ORACLE names a folder of pages, each <name>.html with the dump of the
// .NET version next to it in <name>.out.json (the jsonLd object of Features.cs).
TEST_CASE("json-ld as .NET: oracle folder") {
    const char* dir = std::getenv("FHP_JSONLD_ORACLE");
    if (!dir) return;
    std::vector<std::string> failed;
    Stats stats;
    for (const auto& input : html_files(dir)) {
        std::string name = input.stem().string();
        fs::path out = input;
        out.replace_extension(".out.json");
        Json expected = test::parse_json(test::read_file(out.string()));
        if (!expected["exception"].text.empty()) continue; // .NET threw (a lone surrogate written as \uD800)
        compare(name, test::read_file(input.string()), expected, stats, failed);
    }
    for (std::size_t i = 0; i < failed.size() && i < 60; ++i) MESSAGE(failed[i]);
    MESSAGE(stats.pages << " oracle pages: " << stats.items << " items, " << stats.errors << " errors; "
                        << failed.size() << " differ");
    CHECK(failed.empty());
}

// ----- the tests of JsonLdTests (.NET) -----

TEST_CASE("json-ld: a product with an offer") {
    auto data = read(page({R"({"@context":"https://schema.org","@type":"Product","name":"X","offers":{"@type":"Offer","price":"21699","priceCurrency":"RUB"}})"}));
    REQUIRE(data.items().size() == 1);
    CHECK(data.errors().empty());
    const StructuredItem& product = data.items()[0];
    CHECK(product.source() == StructuredDataSource::JsonLd);
    CHECK(product.types() == V{"Product"});
    CHECK(product.is("Product"));
    CHECK(product.is("product"));
    CHECK(product.is("https://schema.org/Product"));
    CHECK_FALSE(product.is("Offer"));
    CHECK(product.get_string("name") == "X");

    auto offer = product.get_item("offers");
    REQUIRE(offer);
    CHECK(offer->is("Offer"));
    CHECK(dec(offer->get_decimal("price")) == "21699");
    CHECK(offer->get_string("price") == "21699");
    CHECK(offer->get_string("priceCurrency") == "RUB");
    CHECK(data.find("Product") == product);
    CHECK(dec(data.find("Offer")->get_decimal("price")) == "21699");
}

TEST_CASE("json-ld: @graph is opened (M.Video)") {
    auto data = read(page({R"J({"@context":"https://schema.org/","@graph":[{"@type":"BreadcrumbList","itemListElement":[{"@type":"ListItem","position":1,"name":"Главная","item":"https://www.mvideo.ru/"}]},
{"@type":"Product","name":"Смартфон Apple iPhone 16 128GB Black (без RuStore)","sku":"30074323","brand":{"@type":"Brand","name":"Apple"},
"offers":{"@type":"Offer","url":"https://www.mvideo.ru/products/30074323","price":69999,"priceCurrency":"RUB","availability":"https://schema.org/InStock"}}]})J"}));
    CHECK(first_types(data) == V{"BreadcrumbList", "Product"});
    auto product = data.find("Product");
    REQUIRE(product);
    CHECK(product->get_item("brand")->get_string("name") == "Apple");
    CHECK(product->get_string("sku") == "30074323");
    CHECK(dec(product->get_item("offers")->get_decimal("price")) == "69999");
    CHECK(product->get_item("offers")->get_string("price") == "69999");
    CHECK(product->get_item("offers")->get_string("availability") == "https://schema.org/InStock");
    CHECK(data.find("ListItem")->get_string("name") == "Главная");
}

TEST_CASE("json-ld: an array at the top and variants (Nike)") {
    auto data = read(page({R"([{"@context":"https://schema.org","@type":"ProductGroup","@id":"https://www.nike.com/t/air-force-1#group","name":"Air Force 1 Low Men's Shoes","productGroupID":"XVPIszaq",
"hasVariant":[{"@type":"Product","name":"Size 6","size":"6","offers":{"@type":"Offer","price":73.97,"priceCurrency":"USD"}},
{"@type":"Product","name":"Size 6.5","size":"6.5","offers":{"@type":"Offer","price":"73.97","priceCurrency":"USD","availability":"https://schema.org/OutOfStock"}}]}])"}));
    REQUIRE(data.items().size() == 1);
    CHECK(data.items()[0].id() == "https://www.nike.com/t/air-force-1#group");
    CHECK_FALSE(data.items()[0].is("Product"));
    auto variants = data.find_all("Product");
    REQUIRE(variants.size() == 2);
    CHECK(variants[0].get_string("size") == "6");
    CHECK(variants[1].get_string("size") == "6.5");
    CHECK(variants[0].get_item("offers")->get_decimal("price") == Decimal::parse("73.97"));
    CHECK(variants[1].get_item("offers")->get_decimal("price") == Decimal::parse("73.97"));
    CHECK(data.items()[0].get_items("hasVariant").size() == 2);
    CHECK(data.find_by_id("https://www.nike.com/t/air-force-1#group") == data.items()[0]);
}

TEST_CASE("json-ld: a trailing comma after the block (Kaspi)") {
    auto data = read(R"(<script type="application/ld+json">
{"@context":"https://schema.org","@type":"BreadcrumbList","itemListElement":[
{"@type":"ListItem","position":1,"item":{"@id":"https://kaspi.kz/shop/","name":"Kaspi Магазин"}},
{"@type":"ListItem","position":2,"item":{"@id":"https://kaspi.kz/shop/c/smartphones%20and%20gadgets","name":"Телефоны и гаджеты"}},
{"@type":"ListItem","position":3,"item":{"@id":"https://kaspi.kz/shop/c/smartphones","name":"Смартфоны"}}]},
</script>)");
    CHECK(data.errors().empty());
    auto crumbs = data.find("BreadcrumbList")->get_items("itemListElement");
    REQUIRE(crumbs.size() == 3);
    // "item" has a name of its own: a crumb, not a reference to follow
    V names, positions;
    for (const auto& c : crumbs) {
        names.push_back(*c.get_item("item")->get_string("name"));
        positions.push_back(*c.get_string("position"));
    }
    CHECK(names == V{"Kaspi Магазин", "Телефоны и гаджеты", "Смартфоны"});
    CHECK(positions == V{"1", "2", "3"});
    CHECK(crumbs[2].get_url("item") == "https://kaspi.kz/shop/c/smartphones");
}

TEST_CASE("json-ld: relative addresses are made absolute") {
    const std::string block = R"({"@context":"https://schema.org","@type":"BreadcrumbList","itemListElement":[
{"@type":"ListItem","position":1,"name":"Главная","item":"/"},
{"@type":"ListItem","position":2,"name":"Электроника","item":"/c/el"},
{"@type":"ListItem","position":3,"item":{"@id":"/c/phones","name":"Смартфоны"}}]})";
    auto crumbs = read(page({block}), "https://shop.example.com/p/iphone-16").find("BreadcrumbList")->get_items("itemListElement");
    V urls;
    for (const auto& c : crumbs) urls.push_back(*c.get_url("item"));
    CHECK(urls == V{"https://shop.example.com/", "https://shop.example.com/c/el", "https://shop.example.com/c/phones"});
    // without the address of the page they stay as written
    crumbs = read(page({block})).find("BreadcrumbList")->get_items("itemListElement");
    CHECK(crumbs[1].get_url("item") == "/c/el");
}

TEST_CASE("json-ld: images as strings, arrays and objects") {
    auto data = read(page({R"({"@type":"Product","name":"x",
 "image":["/i/1.jpg",{"@type":"ImageObject","url":"https://cdn.example.com/2.jpg"},{"@type":"ImageObject","contentUrl":"3.jpg"}],
 "logo":{"@type":"ImageObject","url":"/logo.png"}})"}),
                     "https://example.com/p/1");
    const StructuredItem& product = data.items().at(0);
    CHECK(product.get_url("image") == "https://example.com/i/1.jpg");
    CHECK(product.get_urls("image") == V{"https://example.com/i/1.jpg", "https://cdn.example.com/2.jpg", "https://example.com/p/3.jpg"});
    CHECK(product.get_url("logo") == "https://example.com/logo.png");
    CHECK_FALSE(product.get_url("video"));
    CHECK(product.get_urls("video").empty());
}

TEST_CASE("json-ld: HTML entities in strings are decoded") {
    auto data = read(page({R"({"@type":"Product","name":"Сметана 15%, 250&nbsp;г","brand":"Tom &amp; Jerry","description":"AT&T  "})"}));
    const StructuredItem& product = data.items().at(0);
    CHECK(product.get_string("name") == "Сметана 15%, 250\xC2\xA0г");
    CHECK(product.get_string("brand") == "Tom & Jerry");
    CHECK(product.get_string("description") == "AT&T");
    // the value itself is as the page wrote it
    CHECK(product.value().find("brand")->text() == "Tom &amp; Jerry");
}

TEST_CASE("json-ld: references by id are followed (Yoast)") {
    auto data = read(page({R"({"@context":"https://schema.org","@graph":[
 {"@type":"WebPage","@id":"https://example.com/p/#webpage","name":"Page","breadcrumb":{"@id":"https://example.com/p/#breadcrumb"},"isPartOf":{"@id":"https://example.com/#website"}},
 {"@type":"BreadcrumbList","@id":"https://example.com/p/#breadcrumb","itemListElement":[{"@type":"ListItem","position":1,"name":"Home"}]},
 {"@type":"WebSite","@id":"https://example.com/#website","name":"Example","publisher":{"@id":"https://example.com/#org"}},
 {"@type":"Organization","@id":"https://example.com/#org","name":"Example Inc.","logo":{"@type":"ImageObject","@id":"https://example.com/#logo","url":"https://example.com/logo.png"}}]})"}));
    auto web_page = data.find("WebPage");
    REQUIRE(web_page);
    CHECK(data.find("BreadcrumbList") == web_page->get_item("breadcrumb"));
    CHECK(web_page->get_item("isPartOf")->get_item("publisher")->get_string("name") == "Example Inc.");
    // an id that is nowhere on the page: the reference itself
    auto missing = read(page({R"({"@type":"WebPage","breadcrumb":{"@id":"#none"}})"})).items().at(0).get_item("breadcrumb");
    REQUIRE(missing);
    CHECK(missing->id() == "#none");
    CHECK(missing->types().empty());
    // nested items are found by id too; references are not items
    CHECK(data.find_by_id("https://example.com/#logo")->get_url("url") == "https://example.com/logo.png");
    CHECK(data.find_by_id("https://example.com/p/#breadcrumb")->is("BreadcrumbList"));
    CHECK_FALSE(data.find_by_id("#none"));
}

TEST_CASE("json-ld: get_url of a reference is the address of the item") {
    auto data = read(page({R"({"@context":"https://schema.org","@graph":[
 {"@type":"Article","@id":"https://example.com/p/#article","image":{"@id":"https://example.com/p/#primaryimage"},"thumbnailUrl":"https://example.com/t.jpg"},
 {"@type":"ImageObject","@id":"https://example.com/p/#primaryimage","url":"https://example.com/photo.jpg","contentUrl":"https://example.com/photo.jpg"}]})"}));
    auto article = data.find("Article");
    REQUIRE(article);
    CHECK(article->get_url("image") == "https://example.com/photo.jpg");
    CHECK(article->get_urls("image") == V{"https://example.com/photo.jpg"});
    // an id that is nowhere on the page: the id itself, as before
    CHECK(read(page({R"({"@type":"Article","image":{"@id":"https://example.com/#none"}})"})).items().at(0).get_url("image") ==
          "https://example.com/#none");
}

TEST_CASE("json-ld: the blocks of the page in order, with positions") {
    const std::string first = R"(<script type="application/ld+json">{"@type":"Organization","name":"A"}</script>)";
    const std::string second = R"(<script type="application/ld+json">[{"@type":"WebSite"},{"@type":"Product","name":"B"}]</script>)";
    std::string html = "<html><head><title>t</title>" + first + "<script>var x = {\"@type\":\"Product\"};</script>" +
                       R"(<script type="application/json">{"@type":"Product"}</script></head><body><p>text</p>)" + second +
                       "</body></html>";
    auto data = read(html);
    CHECK(first_types(data) == V{"Organization", "WebSite", "Product"});
    CHECK(data.items()[0].position() == html.find(first));
    CHECK(data.items()[1].position() == html.find(second));
    CHECK(data.items()[1].position() == data.items()[2].position());
}

TEST_CASE("json-ld: the type attribute") {
    for (std::string type : {"application/ld+json", "APPLICATION/LD+JSON", " application/ld+json ", "application/ld+json; charset=utf-8"}) {
        CAPTURE(type);
        CHECK(read("<script type=\"" + type + "\">{\"@type\":\"Thing\"}</script>").items().size() == 1);
    }
    for (std::string type : {"application/json", "text/javascript", "application/ld+json2", "", "appl\xC4\xB1" "cation/ld+json"}) {
        CAPTURE(type);
        CHECK(read("<script type=\"" + type + "\">{\"@type\":\"Thing\"}</script>").items().empty());
    }
    CHECK(read("<script>{\"@type\":\"Thing\"}</script>").items().empty());
}

TEST_CASE("json-ld: types") {
    auto item = read(page({R"({"@type":["http://schema.org/Product","schema:Thing","https://example.com/vocab/Widget",""," "]})"})).items().at(0);
    CHECK(item.types() == V{"Product", "Thing", "https://example.com/vocab/Widget"});
    CHECK(item.is("thing"));
    CHECK(item.to_string() == "Product, Thing, https://example.com/vocab/Widget");

    auto untyped = read(page({R"({"name":"no type"})"})).items().at(0);
    CHECK(untyped.types().empty());
    CHECK(untyped.get_string("name") == "no type");
    CHECK(untyped.to_string() == "(no type)");

    // find_all compares the whole type
    auto data = read(page({R"({"@type":"NewsArticle","author":{"@type":"Person","name":"A"}})"}));
    CHECK_FALSE(data.find("Article"));
    CHECK(data.find("person")->get_string("name") == "A");

    // the case as .NET's OrdinalIgnoreCase compares it
    auto greek = read(page({R"({"@type":"Ǆ Σ ᾀ","@id":" #x "})"})).items().at(0);
    CHECK(greek.is("ǆ ς ᾈ"));
    CHECK(greek.to_string() == "Ǆ Σ ᾀ #x");
    CHECK_FALSE(read(page({R"({"@type":"I"})"})).items().at(0).is("\xC4\xB1"));
}

TEST_CASE("json-ld: context only is no item") {
    auto data = read(page({R"({"@context":"https://schema.org"})", R"({"@context":"https://schema.org","@graph":[]})", "[]", "{}", "42", "\"text\""}));
    CHECK(data.items().empty());
    CHECK(data.errors().empty());
    CHECK(read("<script type=\"application/ld+json\"></script><script type=\"application/ld+json\">  </script>").items().empty());
}

TEST_CASE("json-ld: a graph root with a type of its own is an item too") {
    auto data = read(page({R"({"@type":"WebPage","name":"page","@graph":[{"@type":"Product","name":"p"}]})"}));
    CHECK(first_types(data) == V{"WebPage", "Product"});
    CHECK(data.find_all("Product").size() == 1); // the graph is not walked twice
}

TEST_CASE("json-ld: raw line breaks and tabs in strings") {
    auto data = read(page({"{\"@type\":\"Product\",\"name\":\"Line one\nline two\",\"description\":\"a\tb\r\nc\x01\"}"}));
    CHECK(data.errors().empty());
    CHECK(data.items().at(0).get_string("name") == "Line one\nline two");
    CHECK(data.items().at(0).get_string("description") == "a\tb\r\nc\x01");
}

TEST_CASE("json-ld: bad escapes in strings") {
    auto item = read(page({R"({"@type":"Product","name":"Men\'s shoes","sku":"A\B\x","ok":"A\"\\\/","half":"\u12"})"})).items().at(0);
    CHECK(item.get_string("name") == "Men's shoes");
    CHECK(item.get_string("sku") == R"(A\B\x)");
    CHECK(item.get_string("ok") == "A\"\\/");
    CHECK(item.get_string("half") == R"(\u12)");
}

TEST_CASE("json-ld: wrappers, comments and trailing commas") {
    for (std::string block : {
             std::string(R"(<![CDATA[{"@type":"Thing","name":"a"}]]>)"),
             std::string("//<![CDATA[\n{\"@type\":\"Thing\",\"name\":\"a\"}\n//]]>"),
             std::string(R"(<!--{"@type":"Thing","name":"a"}-->)"),
             std::string(R"({"@type":"Thing","name":"a"};)"),
             std::string(R"( {"@type":"Thing","name":"a",} ; )"),
             std::string("/* made by a plugin */ {\"@type\":\"Thing\", // a comment\n  \"name\":\"a\"}"),
             std::string(R"([{"@type":"Thing","name":"a"},])"),
         }) {
        CAPTURE(block);
        auto data = read(page({block}));
        CHECK(data.errors().empty());
        REQUIRE(data.items().size() == 1);
        CHECK(data.items()[0].get_string("name") == "a");
    }
}

TEST_CASE("json-ld: several objects in one block") {
    for (std::string block : {
             std::string(R"({"@type":"Organization"}{"@type":"Product"})"),
             std::string(R"({"@type":"Organization"} {"@type":"Product"})"),
             std::string(R"({"@type":"Organization"},{"@type":"Product"})"),
             std::string("{\"@type\":\"Organization\",\"name\":\"a\nb\"},\n{\"@type\":\"Product\"}"),
         }) {
        CAPTURE(block);
        auto data = read(page({block}));
        CHECK(data.errors().empty());
        CHECK(first_types(data) == V{"Organization", "Product"});
    }
}

TEST_CASE("json-ld: a block escaped as HTML") {
    auto data = read(page({R"({&quot;@type&quot;:&quot;Product&quot;,&quot;name&quot;:&quot;Tom &amp;amp; Jerry&quot;})", "{&#34;@type&#34;:&#34;Thing&#34;}"}));
    CHECK(data.errors().empty());
    CHECK(data.find("Product")->get_string("name") == "Tom & Jerry");
    CHECK(data.find("Thing"));
    // mangled beyond that (seen on a page of the Telegraph): an error
    CHECK(read(page({"{ & #34;@type&# 34;: & #34;Thing&# 34;}"})).errors().size() == 1);
}

TEST_CASE("json-ld: a broken block is an error, and the others are read") {
    std::string html = page({R"({"@type":"Organization","name":"A"})", R"({"@type":"Product","name":"B" "price":1})", "undefined", R"({"@type":"Thing"})"});
    auto data = read(html);
    CHECK(first_types(data) == V{"Organization", "Thing"});
    REQUIRE(data.errors().size() == 2);
    std::vector<std::size_t> scripts;
    for (std::size_t i = html.find("<script"); i != std::string::npos; i = html.find("<script", i + 1)) scripts.push_back(i);
    for (const auto& e : data.errors()) {
        CHECK(e.source == StructuredDataSource::JsonLd);
        CHECK_FALSE(e.message.empty());
    }
    CHECK(data.errors()[0].position == scripts[1]);
    CHECK(data.errors()[1].position == scripts[2]);
    CHECK(data.errors()[0].to_string().starts_with("JsonLd at "));

    // what was read before the mistake is kept
    data = read(page({R"({"@type":"Organization"}{"@type":"Product" "name":"x"})"}));
    CHECK(first_types(data) == V{"Organization"});
    CHECK(data.errors().size() == 1);
}

TEST_CASE("json-ld: hostile blocks do not throw or hang") {
    auto start = std::chrono::steady_clock::now();
    auto data = read(page({
        std::string(100000, '['),
        repeat("{\"a\":", 70) + "1" + std::string(70, '}'),
        "{\"a\":\"" + std::string(99999, '\\') + "\"}",
        "\"" + std::string(1000000, 'x'),
        std::string(50000, '{') + std::string(50000, '}'),
        repeat("[", 7) + "{\"@type\":\"Deep\"}" + repeat("]", 7),
    }));
    auto elapsed = std::chrono::steady_clock::now() - start;
    CHECK(elapsed < std::chrono::seconds(10));
    CHECK(first_types(data) == V{"Deep"});
    CHECK(data.errors().size() == 5);

    // deep but legal: found within the limits, not walked past them
    auto deep = read(page({repeat("{\"a\":", 60) + "{\"@type\":\"Thing\"}" + std::string(60, '}')}));
    CHECK(deep.errors().empty());
    CHECK(deep.find_all("Thing").size() == 1);
}

TEST_CASE("json-ld: strings from any value") {
    auto item = read(page({R"({"@type":"Thing","s":"  a  ","n":1.50,"t":true,"f":false,"z":null,"e":"","w":"   ","arr":["", "first", "second"],
 "nums":[1, "2", null, {"@value":"3"}, {"x":1}, [4]],"v":{"@value":"value","@language":"ru"},"o":{"name":"x"}})"})).items().at(0);
    CHECK(item.get_string("s") == "a");
    CHECK(item.get_string("n") == "1.50");
    CHECK(item.get_string("t") == "true");
    CHECK(item.get_string("f") == "false");
    CHECK_FALSE(item.get_string("z"));
    CHECK_FALSE(item.get_string("e"));
    CHECK_FALSE(item.get_string("w"));
    CHECK(item.get_string("arr") == "first");
    CHECK(item.get_strings("arr") == V{"first", "second"});
    CHECK(item.get_strings("nums") == V{"1", "2", "3", "4"});
    CHECK(item.get_strings("s") == V{"a"});
    CHECK(item.get_strings("missing").empty());
    CHECK(item.get_string("v") == "value");
    CHECK_FALSE(item.get_string("o"));
    CHECK_FALSE(item.get_string("missing"));
    CHECK(item.has("z"));
    CHECK_FALSE(item.has("missing"));
    CHECK(item.get_items("s").empty());
    CHECK(item.get_items("o").size() == 1);
    CHECK(item.get_items("nums").size() == 2);
    CHECK_FALSE(item.get_item("missing"));
}

TEST_CASE("json-ld: numbers") {
    auto item = read(page({R"({"@type":"Offer","a":2599000,"b":"86.99","c":"1 990","d":"1 990,50","e":"1,990.50","f":"1.990,50","g":"1,990","h":"12,5",
 "i":"1,000,000","j":"1.000.000","k":"-5","l":"$86.99","m":"","n":"abc","o":["", "7"],"p":{"@value":"8.5"},"q":true,"r":"1'990","s":"+3","t":1e3,"u":"0.0"})"})).items().at(0);
    CHECK(dec(item.get_decimal("a")) == "2599000");
    CHECK(dec(item.get_decimal("b")) == "86.99");
    CHECK(dec(item.get_decimal("c")) == "1990");
    CHECK(dec(item.get_decimal("d")) == "1990.50");
    CHECK(dec(item.get_decimal("e")) == "1990.50");
    CHECK(dec(item.get_decimal("f")) == "1990.50");
    CHECK(dec(item.get_decimal("g")) == "1990");
    CHECK(dec(item.get_decimal("h")) == "12.5");
    CHECK(dec(item.get_decimal("i")) == "1000000");
    CHECK(dec(item.get_decimal("j")) == "1000000");
    CHECK(dec(item.get_decimal("k")) == "-5");
    CHECK_FALSE(item.get_decimal("l"));
    CHECK_FALSE(item.get_decimal("m"));
    CHECK_FALSE(item.get_decimal("n"));
    CHECK(dec(item.get_decimal("o")) == "7");
    CHECK(dec(item.get_decimal("p")) == "8.5");
    CHECK_FALSE(item.get_decimal("q"));
    CHECK(dec(item.get_decimal("r")) == "1990");
    CHECK(dec(item.get_decimal("s")) == "3");
    CHECK(dec(item.get_decimal("t")) == "1000");
    CHECK(dec(item.get_decimal("u")) == "0.0");
    CHECK(*item.get_decimal("u") == *Decimal::parse("0"));
    CHECK_FALSE(item.get_decimal("missing"));
    CHECK(item.get_decimal("b")->to_double() == 86.99);
}

TEST_CASE("json-ld: an empty document and the free function") {
    StructuredData empty;
    CHECK(empty.items().empty());
    CHECK(empty.errors().empty());
    CHECK_FALSE(empty.find("Product"));
    CHECK_FALSE(empty.find_by_id("x"));
    CHECK(empty.find_all("Product").empty());
    CHECK(read("").items().empty());
    CHECK(read("<p>no data</p>").items().empty());

    const std::string url = "https://example.com/p/1";
    std::string html = page({R"({"@type":"Product","name":"X","image":"/1.jpg","offers":{"@type":"Offer","price":"10"}})"});
    auto data = json_ld(html, url);
    REQUIRE(data.items().size() == 1);
    CHECK(data.items()[0].value() == read(html, url).items().at(0).value());
    CHECK(data.find("Product")->get_url("image") == "https://example.com/1.jpg");
    CHECK(dec(data.find("Offer")->get_decimal("price")) == "10");
    CHECK(json_ld("").items().empty());
}

TEST_CASE("json-ld: items outlive the document") {
    StructuredData data;
    std::optional<StructuredItem> item;
    {
        std::string html = page({R"({"@type":"Product","name":"kept","offers":{"@type":"Offer","price":1}})"});
        Document doc = Document::parse_view(html);
        data = doc.json_ld();
        item = doc.json_ld().find("Offer");
    }
    CHECK(data.items().at(0).get_string("name") == "kept");
    CHECK(data.items().at(0).value().is_object());
    REQUIRE(item);
    CHECK(dec(item->get_decimal("price")) == "1"); // the item keeps its data alive
    StructuredData copy = data;
    data = StructuredData();
    CHECK(copy.find("Product")->get_string("name") == "kept");
}

TEST_CASE("json-ld: non-ASCII and surrogates") {
    auto item = read(page({"{\"@type\":\"Thing\",\"name\":\"Ёлка 🎄 \\ud83c\\udf84\",\"bad\":\"\xED\xA0\x80x\",\"esc\":\"\\ud800x\"}"})).items().at(0);
    CHECK(item.get_string("name") == "Ёлка 🎄 🎄");
    // a lone surrogate (not UTF-8: CESU bytes) reads as U+FFFD, as .NET reads such bytes
    CHECK(item.get_string("bad") == "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBDx");
    // escaped: .NET throws when the string is read; here it is U+FFFD
    CHECK(item.get_string("esc") == "\xEF\xBF\xBDx");
}

TEST_CASE("json-ld: addresses as .NET's Uri writes them") {
    struct Case {
        const char* link;
        const char* url;
    };
    // checked against .NET 10 (StructuredItem.GetUrl with the page URL of the conformance data)
    const Case cases[] = {
        {"a\xEF\xBF\xBD" "b", "https://example.com/catalog/a%EF%BF%BDb"},
        {"x?q=\xEF\xBF\xBD", "https://example.com/catalog/x?q=%EF%BF%BD"},
        {"a\xEE\x80\x80" "b", "https://example.com/catalog/a%EE%80%80b"},
        {"x?q=\xEE\x80\x80", "https://example.com/catalog/x?q=\xEE\x80\x80"},
        {"x?q=\xC2\x80", "https://example.com/catalog/x?q=%C2%80"},
        {"/%E2%82%AC?%e2%82%ac", "https://example.com/\xE2\x82\xAC?\xE2\x82\xAC"},
        {"a%zz", "https://example.com/catalog/a%25zz"},
        {"/%41%zz", "https://example.com/A%25zz"},
        {"x?q=%zz#%y", "https://example.com/catalog/x?q=%25zz#%25y"},
        {"http://x.com/a%zz", "http://x.com/a%zz"},
        {"http://schem\\'.org/O", "http://schem\\'.org/O"},
        {"//", "//"},
        {"//x.com:99999/", "//x.com:99999/"},
        {"//x.com\\y", "//x.com\\y"},
        {"//user:pw@x.com/", "https://user:pw@x.com/"},
        {"//[::1]:8080/a", "https://[::1]:8080/a"},
        {":https://schema.org", "https://example.com/catalog/:https://schema.org"},
    };
    for (const Case& c : cases) {
        CAPTURE(c.link);
        JsonValue v = JsonValue::object();
        v.add("u", JsonValue::string(c.link));
        auto data = read(page({"{\"@type\":\"T\",\"u\":" + v.find("u")->to_json() + "}"}), page_url);
        REQUIRE(data.items().size() == 1);
        CHECK(data.items()[0].get_url("u") == c.url);
    }
}

// ----- the JSON reader -----

TEST_CASE("json: what System.Text.Json accepts and rejects") {
    // read as a block: true when there is no error
    auto values = [](std::string_view text, std::size_t& count) {
        auto data = read(page({std::string(text)}));
        count = data.items().size();
        return data.errors().empty();
    };
    std::size_t n = 0;
    // read (counting the items)
    for (std::string_view text : {R"({"@type":"A"}1)", R"(true{"@type":"A"})", R"("a""b"{"@type":"A"})", "[1,]",
                                  R"({"@type":"A",})", R"([{"@type":"A"},/*x*/])", "/* only */", R"({"a":/*c*/1})",
                                  R"({/*c*/"a":1})", R"([1/*c*/,2])", R"({"a" :1})"}) {
        CAPTURE(text);
        CHECK(values(text, n));
    }
    // not read
    for (std::string_view text : {R"({"@type":"A" /*c*/ : 1})", R"({"@type" /*c*/ :"A"})", "{\"@type\":\"A\"} // x\xE2\x80\xA8y",
                                  "\xEF\xBB\xBF{\"@type\":\"A\"}", R"({"p":01})", R"(1{"@type":"A"})", "[,]",
                                  R"({"@type":"A",,})", R"({"p":tRue})", R"({"p":NaN})", R"({"p":-})", R"({"p":1.})",
                                  R"({"p":.5})", R"({"p":+1})", R"({"p":1e})", R"({'p':1})", R"({p:1})", "{\"p\":\"\\x\"x}"}) {
        CAPTURE(text);
        CHECK_FALSE(values(text, n));
    }
    // the depth: 64 levels, not 65
    CHECK(JsonValue::parse(std::string(64, '[') + std::string(64, ']')));
    CHECK_FALSE(JsonValue::parse(std::string(65, '[') + std::string(65, ']')));

    std::string error;
    auto v = JsonValue::parse(R"( {"a":1,"a":[true,null,"x\u00e9\n"],"b":-0.5e-3,} )", &error);
    REQUIRE(v);
    CHECK(v->size() == 3);
    CHECK(v->find("a")->is_array()); // the last one
    CHECK(v->find("b")->text() == "-0.5e-3");
    CHECK(v->to_json() == R"({"a":1,"a":[true,null,"xé\n"],"b":-0.5e-3})");
    CHECK_FALSE(JsonValue::parse("{} {}", &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("decimal: as .NET reads and writes it") {
    struct Case {
        const char* json;
        const char* value;
    };
    // checked against .NET 10 (JsonElement.TryGetDecimal and decimal.ToString)
    for (Case c : std::initializer_list<Case>{
             {"-0", "0"}, {"-0.00", "0.00"}, {"1.50e1", "15.0"}, {"1e-30", "0.0000000000000000000000000000"},
             {"12345678901234567890123456789012", "null"}, {"0.000000000000000000000000000001", "0.0000000000000000000000000000"},
             {"1E+2", "100"}, {"79228162514264337593543950335", "79228162514264337593543950335"},
             {"79228162514264337593543950336", "null"}, {"7922816251426433759354395033.55", "7922816251426433759354395034"},
             {"0.0e5", "0"}}) {
        CAPTURE(c.json);
        CHECK(dec(Decimal::from_json(c.json)) == c.value);
    }
    CHECK(dec(Decimal::parse("-0")) == "0");
    CHECK(dec(Decimal::parse("+1.5")) == "1.5");
    CHECK(dec(Decimal::parse(".5")) == "0.5");
    CHECK(dec(Decimal::parse("5.")) == "5");
    CHECK(dec(Decimal::parse(".")) == "null");
    CHECK(dec(Decimal::parse("1e5")) == "null");
    CHECK(*Decimal::parse("1.5") == *Decimal::parse("1.500"));
    CHECK_FALSE(*Decimal::parse("1.5") == *Decimal::parse("-1.5"));
}
