// Conformance of the features with z3l.FastHtmlParser (.NET): testdata/features holds what the .NET version makes of
// the parser's pages (expected-conformance, for testdata/conformance/input) and of the feature pages (expected, for
// testdata/features/input), written by tools/conformance (see its README for the format). Attributes(), Forms(),
// Form(), Markdown() and Sanitize() must give exactly the same on every page.

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "fasthtmlparser/fasthtmlparser.hpp"
#include "test_util.hpp"

namespace fs = std::filesystem;
using namespace fasthtmlparser;
using test::Json;

namespace {

/// The page URL the .NET dump uses.
constexpr std::string_view page_url = "https://Example.com:443/catalog/page-1.html?sort=asc#top";

fs::path testdata() { return fs::path(FASTHTMLPARSER_TESTDATA); }

std::vector<fs::path> files(const fs::path& dir, const std::string& ext) {
    std::vector<fs::path> v;
    for (const auto& e : fs::directory_iterator(dir))
        if (e.is_regular_file() && e.path().extension() == ext) v.push_back(e.path());
    std::sort(v.begin(), v.end());
    return v;
}

Json boolean(bool b) {
    Json j;
    j.type = Json::Type::boolean;
    j.b = b;
    return j;
}

Json object(std::vector<std::string> keys, std::vector<Json> values) {
    Json j;
    j.type = Json::Type::object;
    j.keys = std::move(keys);
    j.values = std::move(values);
    return j;
}

Json index(const Node& n) { return Json::num(static_cast<long long>(n.index())); }

Json fields(const std::vector<FormField>& fields) {
    std::vector<Json> out;
    for (const auto& [name, value] : fields) out.push_back(Json::arr({Json::str(name), Json::str(value)}));
    return Json::arr(std::move(out));
}

Json attributes(const Document& doc) {
    std::vector<Json> out;
    for (const Node& n : doc.nodes()) {
        std::vector<TagAttribute> list = n.attributes();
        if (list.empty()) continue;
        std::vector<Json> items;
        for (const TagAttribute& a : list)
            items.push_back(Json::arr({Json::str(a.name.str()), Json::str(a.value.str()), Json::str(std::string(a.body)),
                                       boolean(a.has_value)}));
        out.push_back(Json::arr({index(n), Json::arr(std::move(items))}));
    }
    return Json::arr(std::move(out));
}

Json forms(const Document& doc) {
    std::vector<Json> out;
    for (const Form& f : doc.forms()) {
        std::vector<Json> controls, by_submitter;
        for (const Node& c : f.controls()) {
            controls.push_back(index(c));
            by_submitter.push_back(Json::arr({index(c), fields(f.fields(c))}));
        }
        out.push_back(object({"tag", "action", "method", "enctype", "controls", "fields", "fieldsBySubmitter"},
                             {index(f.node()), Json::str(f.action()), Json::str(std::string(f.method())),
                              Json::str(std::string(f.enctype())), Json::arr(std::move(controls)), fields(f.fields()),
                              Json::arr(std::move(by_submitter))}));
    }
    return Json::arr(std::move(out));
}

Json form_of(const Document& doc) {
    std::vector<Json> out;
    for (const Node& n : doc.nodes())
        if (auto f = n.form()) out.push_back(Json::arr({index(n), index(f->node())}));
    return Json::arr(std::move(out));
}

/// The first difference of two dumps, with some context.
std::string where(const std::string& got, const std::string& want) {
    std::size_t i = 0;
    while (i < got.size() && i < want.size() && got[i] == want[i]) ++i;
    std::size_t from = i > 120 ? i - 120 : 0;
    return "\n  c++:  ..." + got.substr(from, 300) + "\n  .net: ..." + want.substr(from, 300);
}

} // namespace

TEST_CASE("attributes and forms as .NET") {
    struct Set {
        fs::path input, expected;
    };
    const Set sets[] = {
        {testdata() / "conformance" / "input", testdata() / "features" / "expected-conformance"},
        {testdata() / "features" / "input", testdata() / "features" / "expected"},
    };
    std::vector<std::string> failed;
    std::size_t pages = 0, tags = 0, form_count = 0, form_ofs = 0;
    for (const Set& set : sets) {
        auto inputs = files(set.input, ".html");
        REQUIRE(!inputs.empty());
        for (const auto& input : inputs) {
            std::string name = input.stem().string();
            Json expected = test::parse_json(test::read_file((set.expected / (name + ".json")).string()));
            Document doc = Document::parse(test::read_file(input.string()), page_url);
            ++pages;
            tags += expected["attributes"].items.size();
            form_count += expected["forms"].items.size();
            form_ofs += expected["formOf"].items.size();

            auto check = [&](const char* key, const Json& got) {
                std::string g = got.dump(), w = expected[key].dump();
                if (g != w) failed.push_back(name + " " + key + where(g, w));
            };
            check("attributes", attributes(doc));
            check("forms", forms(doc));
            check("formOf", form_of(doc));
        }
    }
    for (const auto& f : failed) MESSAGE(f);
    MESSAGE(pages << " pages: " << tags << " tags with attributes, " << form_count << " forms, " << form_ofs
                  << " tags with a form compared");
    CHECK(pages == 613);
    CHECK(failed.empty());
}

TEST_CASE("markdown as .NET") {
    struct Set {
        fs::path input, expected;
    };
    const Set sets[] = {
        {testdata() / "conformance" / "input", testdata() / "features" / "expected-conformance"},
        {testdata() / "features" / "input", testdata() / "features" / "expected"},
    };
    const MarkdownOptions no_links{.links = false, .images = false};
    const MarkdownOptions links_only{.links = true, .images = false};
    std::vector<std::string> failed;
    std::size_t pages = 0, scopes = 0, bytes = 0;
    for (const Set& set : sets) {
        auto inputs = files(set.input, ".html");
        REQUIRE(!inputs.empty());
        for (const auto& input : inputs) {
            std::string name = input.stem().string();
            Json expected = test::parse_json(test::read_file((set.expected / (name + ".json")).string()));
            const Json& md = expected["markdown"];
            std::string source = test::read_file(input.string());
            Document doc = Document::parse(source, page_url);
            ++pages;

            auto check = [&](const std::string& what, const Json& want, const std::string& got) {
                bytes += got.size();
                if (want.type == Json::Type::string && want.text == got) return;
                std::string w = want.dump(), g = Json::str(got).dump();
                failed.push_back(name + " " + what + where(g, w));
            };
            check("page", md["page"], doc.markdown());
            check("pageNoLinksNoImages", md["pageNoLinksNoImages"], doc.markdown(no_links));
            check("pageLinksOnly", md["pageLinksOnly"], doc.markdown(links_only));
            // HtmlText.ToMarkdown gives null for an empty page
            if (source.empty())
                CHECK(md["text"].type == Json::Type::null);
            else
                check("text", md["text"], html_to_markdown(source));
            for (const Json& scope : md["scopes"].items) {
                Node n = doc.node(static_cast<std::size_t>(scope[0].number()));
                std::string tag = std::to_string(n.index());
                check("scope " + tag, scope[1], n.markdown());
                check("scope " + tag + " no links", scope[2], n.markdown(no_links));
                ++scopes;
            }
        }
    }
    for (std::size_t i = 0; i < failed.size() && i < 40; ++i) MESSAGE(failed[i]);
    MESSAGE(pages << " pages, " << scopes << " scopes, " << bytes << " bytes of Markdown compared; " << failed.size()
                  << " differ");
    CHECK(pages == 613);
    CHECK(failed.empty());
}

namespace {

/// The option sets of the .NET dump (tools/conformance/Features.cs): SanitizeA and SanitizeB.
SanitizeOptions sanitize_a() {
    SanitizeOptions o;
    o.link_rel = "nofollow noopener";
    o.allowed_attributes.erase("style");
    o.allowed_tags.insert("iframe");
    o.removed_with_content.erase("iframe");
    o.allowed_schemes.insert("ftp");
    o.allowed_css_properties.erase("color");
    return o;
}

SanitizeOptions sanitize_b() {
    SanitizeOptions o;
    o.allow_data_attributes = true;
    o.allow_data_images = true;
    o.absolute_urls = false;
    return o;
}

} // namespace

TEST_CASE("sanitize as .NET") {
    struct Set {
        fs::path input, expected;
    };
    const Set sets[] = {
        {testdata() / "conformance" / "input", testdata() / "features" / "expected-conformance"},
        {testdata() / "features" / "input", testdata() / "features" / "expected"},
    };
    const SanitizeOptions a = sanitize_a(), b = sanitize_b();
    std::vector<std::string> failed;
    std::size_t pages = 0, scopes = 0, bytes = 0;
    for (const Set& set : sets) {
        auto inputs = files(set.input, ".html");
        REQUIRE(!inputs.empty());
        for (const auto& input : inputs) {
            std::string name = input.stem().string();
            Json expected = test::parse_json(test::read_file((set.expected / (name + ".json")).string()));
            const Json& sz = expected["sanitize"];
            std::string source = test::read_file(input.string());
            Document doc = Document::parse(source, page_url);
            ++pages;

            auto check = [&](const std::string& what, const Json& want, const std::string& got) {
                bytes += got.size();
                if (want.type == Json::Type::string && want.text == got) return;
                std::string w = want.dump(), g = Json::str(got).dump();
                failed.push_back(name + " " + what + where(g, w));
            };
            check("page", sz["page"], doc.sanitize());
            check("pageA", sz["pageA"], doc.sanitize(a));
            check("pageB", sz["pageB"], doc.sanitize(b));
            check("text", sz["text"], sanitize_html(source));
            for (const Json& scope : sz["scopes"].items) {
                Node n = doc.node(static_cast<std::size_t>(scope[0].number()));
                check("scope " + std::to_string(n.index()), scope[1], n.sanitize());
                ++scopes;
            }
        }
    }
    for (std::size_t i = 0; i < failed.size() && i < 40; ++i) MESSAGE(failed[i]);
    MESSAGE(pages << " pages, " << scopes << " scopes, " << bytes << " bytes of sanitized HTML compared; "
                  << failed.size() << " differ");
    CHECK(pages == 613);
    CHECK(failed.empty());
}
