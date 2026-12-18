// Sanitize(): ported from SanitizerTests and the sanitizer part of ArticleAndSanitizerHardeningTests of
// z3l.FastHtmlParser (.NET): the exact result for the usual cases and for known XSS vectors, linear time on hostile
// markup, and random broken markup whose result has only allowed tags and attributes and does not change when it is
// sanitized again. (.NET parses the result with AngleSharp, a parser that follows the HTML standard; here the result
// is read by this parser.)

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "fasthtmlparser/fasthtmlparser.hpp"
#include "test_util.hpp"

using namespace fasthtmlparser;

namespace {

std::string S(std::string_view html) { return sanitize_html(html); }
std::string S(std::string_view html, const SanitizeOptions& options) { return sanitize_html(html, options); }

std::string repeat(std::string_view s, std::size_t count) {
    std::string out;
    out.reserve(s.size() * count);
    for (std::size_t i = 0; i < count; ++i) out += s;
    return out;
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c | 0x20);
    return s;
}

struct Case {
    const char* html;
    const char* expected;
};

const Case known_cases[] = {
    {"<script>alert(1)</script>hello", "hello"},
    {"<img src=x onerror=alert(1)>", "<img src=\"x\">"},
    {"<a href=\"javascript:alert(1)\">x</a>", "<a>x</a>"},
    {"<a href=\"JaVaScRiPt:alert(1)\">x</a>", "<a>x</a>"},
    {"<a href=\"jav&#x09;ascript:alert(1)\">x</a>", "<a>x</a>"},
    {"<a href=\"jav&#x0A;ascript:alert(1)\">x</a>", "<a>x</a>"},
    {"<a href=\" &#14; javascript:alert(1)\">x</a>", "<a>x</a>"},
    {"<a href=\"java script:alert(1)\">x</a>", "<a>x</a>"},
    {"<a href=\"&#106;&#97;&#118;&#97;&#115;&#99;&#114;&#105;&#112;&#116;&#58;alert(1)\">x</a>", "<a>x</a>"},
    {"<a href=\"vbscript:msgbox(1)\">x</a>", "<a>x</a>"},
    {"<a href=\"data:text/html;base64,PHNjcmlwdD5hbGVydCgxKTwvc2NyaXB0Pg==\">x</a>", "<a>x</a>"},
    {"<svg><style><img src=x onerror=alert(1)></style></svg>", ""},
    {"<svg onload=alert(1)><circle r=1></circle></svg>after", "after"},
    {"<math><mtext><table><mglyph><style><img src=x onerror=alert(1)>", ""},
    {"<noscript><p title=\"</noscript><img src=x onerror=alert(1)>\"></noscript>", ""},
    {"<template><img src=x onerror=1></template>t", "t"},
    {"<title><img src=x onerror=alert(1)></title><style>*{}</style><xmp><script>alert(1)</script></xmp>", ""},
    {"<iframe src=\"https://evil\"></iframe><iframe srcdoc=\"<script>alert(1)</script>\"></iframe>x", "x"},
    {"<form action=\"x\"><input name=a><button>Go</button></form>after", "after"},
    {"<object data=\"x.swf\"></object><embed src=\"x.swf\">e", "e"},
    {"<base href=\"https://evil/\"><meta http-equiv=\"refresh\" content=\"0;url=javascript:alert(1)\"><link "
     "rel=stylesheet href=x>",
     ""},
    {"<div onmouseover=\"alert(1)\" ONCLICK=x OnFocus=y>t</div>", "<div>t</div>"},
    {"<img src=1 alt=\"x`onerror=alert(1)`\">", "<img src=\"1\" alt=\"x`onerror=alert(1)`\">"},
    {"<img src=\"a\" alt='\"><script>alert(1)</script>'>",
     "<img src=\"a\" alt=\"&quot;&gt;&lt;script&gt;alert(1)&lt;/script&gt;\">"},
    {"<p title=\"a\nb\" title=\"second\">x</p>", "<p title=\"a\nb\">x</p>"},
    {"<!-- <img src=x onerror=alert(1)> -->c", "c"},
    // A browser reads "<![CDATA[<img ...>" as a bogus comment; the parser finds the img in it. What is kept of it is
    // checked as any other tag, so the result is still safe.
    {"<![CDATA[<img src=x onerror=alert(1)>]]>d", "<img src=\"x\">]]&gt;d"},
    {"a < b > c &amp; &lt;script&gt; &copy; &nbsp;x", "a &lt; b &gt; c &amp; &lt;script&gt; \xC2\xA9 &nbsp;x"},
    {"<b>unclosed <i>tags", "<b>unclosed <i>tags</i></b>"},
    {"<b><i>bold italic</b> rest</i>", "<b><i>bold italic</i></b> rest"},
    {"<p>one<p>two", "<p>one</p><p>two</p>"},
    {"<ul><li>a<li>b</ul>", "<ul><li>a</li><li>b</li></ul>"},
    {"<table><tr><td>1<td>2</table>", "<table><tr><td>1</td><td>2</td></tr></table>"},
    {"<font color=red face=x size=1>red</font> <center>c</center>",
     "<font color=\"red\" face=\"x\" size=\"1\">red</font> <center>c</center>"},
    {"<x-widget>custom</x-widget>", "custom"},
    {"<img src=\"x\" <script>", ""},
    {"text <img src=x onerror=alert(1)", "text "},
    {"</p></div>stray end tags</b>", "stray end tags"},
    {"<br/><hr/><wbr>", "<br><hr><wbr>"},
    {"<div/>x", "<div></div>x"},
};

SanitizeOptions without(std::string_view attribute) {
    SanitizeOptions o;
    o.allowed_attributes.erase(std::string(attribute));
    return o;
}

/// What this parser makes of sanitized: only allowed elements and attributes, and safe URLs and styles.
void check_safe(const std::string& sanitized, const std::string& input) {
    NameSet tags = SanitizeOptions::default_tags();
    tags.insert({"html", "head", "body"});
    const NameSet& attributes = SanitizeOptions::default_attributes();
    Document doc = Document::parse(sanitized);
    INFO("from: " << input << "\n=> " << sanitized);
    for (const Node& n : doc.nodes()) {
        std::string_view name = n.name();
        if (name.empty() || name[0] == '!' || name[0] == '?') {
            FAIL_CHECK("a comment or declaration: " << name);
            continue;
        }
        CHECK_MESSAGE(tags.contains(name), "<" << name << ">");
        for (const TagAttribute& a : n.attributes()) {
            std::string an = lower(a.name.str());
            CHECK_MESSAGE(attributes.contains(an), an << " on <" << name << ">");
            CHECK(an.rfind("on", 0) != 0);
            if (an == "href" || an == "src" || an == "cite" || an == "srcset") {
                std::string compact;
                for (char c : a.value.str())
                    if (static_cast<unsigned char>(c) > ' ') compact += c;
                compact = lower(compact);
                CHECK(compact.find("javascript:") == std::string::npos);
                CHECK(compact.find("vbscript:") == std::string::npos);
                CHECK(compact.rfind("data:", 0) != 0);
            }
            if (an == "style") {
                std::string v = lower(a.value.str());
                CHECK(v.find("url") == std::string::npos);
                CHECK(v.find("expression") == std::string::npos);
                CHECK(v.find('\\') == std::string::npos);
            }
        }
    }
}

} // namespace

TEST_CASE("sanitize: known cases") {
    for (const Case& c : known_cases) {
        INFO(c.html);
        CHECK(S(c.html) == std::string(c.expected));
    }
}

TEST_CASE("sanitize: relative URLs and allowed schemes stay") {
    CHECK(S("<a href=\"/rel/path\">r</a><a href=#top>h</a><a href=?q=1>q</a><a href=\"mailto:a@b.c\">m</a>"
            "<a href=\"tel:+123\">t</a><a href=\"https://ok.com/a?b=1&amp;c=2\">ok</a>") ==
          "<a href=\"/rel/path\">r</a><a href=\"#top\">h</a><a href=\"?q=1\">q</a><a href=\"mailto:a@b.c\">m</a>"
          "<a href=\"tel:+123\">t</a><a href=\"https://ok.com/a?b=1&amp;c=2\">ok</a>");
}

TEST_CASE("sanitize: URLs are made absolute with the page URL") {
    Document doc = Document::parse(
        "<a href=\"../x?a=1&amp;b=2\">x</a><img src=\"i.png\" srcset=\"s.png 1x, //cdn.example.com/b.png 2x\">",
        "https://example.com/blog/post/");
    CHECK(doc.sanitize() ==
          "<a href=\"https://example.com/blog/x?a=1&amp;b=2\">x</a><img src=\"https://example.com/blog/post/i.png\" "
          "srcset=\"https://example.com/blog/post/s.png 1x, https://cdn.example.com/b.png 2x\">");
    SanitizeOptions relative;
    relative.absolute_urls = false;
    CHECK(doc.sanitize(relative) ==
          "<a href=\"../x?a=1&amp;b=2\">x</a><img src=\"i.png\" srcset=\"s.png 1x, //cdn.example.com/b.png 2x\">");
    // an empty fragment is kept, as .NET's Uri keeps it
    CHECK(Document::parse("<a href=#>x</a>", "https://example.com/a?b#c").sanitize() ==
          "<a href=\"https://example.com/a?b#\">x</a>");
}

TEST_CASE("sanitize: srcset loses only the bad candidates") {
    CHECK(S("<img srcset=\"a.png 1x, javascript:alert(1) 2x, b.png 3x\">") == "<img srcset=\"a.png 1x, b.png 3x\">");
    CHECK(S("<img srcset=\"javascript:alert(1) 2x\">") == "<img>");
}

TEST_CASE("sanitize: data images only when allowed") {
    const char* html = "<img src=\"data:image/png;base64,iVBORw0KGgo=\"><img src=\"data:image/svg+xml;base64,PHN2Zz4=\">";
    CHECK(S(html) == "<img><img>");
    SanitizeOptions o;
    o.allow_data_images = true;
    CHECK(S(html, o) == "<img src=\"data:image/png;base64,iVBORw0KGgo=\"><img>");
}

TEST_CASE("sanitize: styles keep only plain allowed declarations") {
    CHECK(S("<p style=\"color:red;background:url(javascript:alert(1));width:expression(alert(1));font-family: 'Times "
            "New Roman';position:fixed\">s</p>") == "<p style=\"color: red; font-family: 'Times New Roman'\">s</p>");
    CHECK(S("<p style=\"color:\\72 ed; behavior:url(x.htc); -moz-binding:url(x)\">s</p>") == "<p>s</p>");
    CHECK(S("<p style=\"color: red /* */\">s</p>") == "<p>s</p>");
    CHECK(S("<p style=\"background-image: image-set('x.png' 1x)\">s</p>") == "<p>s</p>");
    CHECK(S("<p style=\"color:red\">s</p>", without("style")) == "<p>s</p>");
    // a font name in another script is a letter; a char above U+FFFF is not (.NET sees two surrogates)
    CHECK(S("<p style=\"font-family: \xD0\x90\xD1\x80\xD0\xB8\xD0\xB0\xD0\xBB\">s</p>") ==
          "<p style=\"font-family: \xD0\x90\xD1\x80\xD0\xB8\xD0\xB0\xD0\xBB\">s</p>");
    CHECK(S("<p style=\"font-family: \xF0\x9D\x90\x80\">s</p>") == "<p>s</p>");
}

TEST_CASE("sanitize: the first attribute of the same name is kept, in lower case") {
    CHECK(S("<div ID=a id=b class=c CLASS=d>t</div>") == "<div id=\"a\" class=\"c\">t</div>");
}

TEST_CASE("sanitize: options change what is kept") {
    SanitizeOptions o;
    o.allow_data_attributes = true;
    o.link_rel = "nofollow noopener";
    o.allowed_tags.insert("iframe");
    o.allowed_attributes.insert("allowfullscreen");
    o.allowed_tags.erase("b");
    CHECK(S("<iframe src=\"https://www.youtube.com/embed/x\" allowfullscreen srcdoc=\"<b>\"></iframe><b>bold</b>"
            "<span data-id=7 onclick=x>s</span><a href=/x rel=author>l</a><a rel=author>no href</a>",
            o) == "<iframe src=\"https://www.youtube.com/embed/x\" allowfullscreen></iframe>bold<span data-id=\"7\">s</span>"
                  "<a href=\"/x\" rel=\"nofollow noopener\">l</a><a>no href</a>");

    // what is removed with its content keeps its text when it is taken out of the set
    SanitizeOptions keep_text;
    keep_text.removed_with_content.erase("button");
    CHECK(S("<button>Go</button>", keep_text) == "Go");

    // the sets ignore case
    SanitizeOptions upper;
    upper.allowed_attributes.erase("STYLE");
    CHECK(S("<p style=\"color:red\">s</p>", upper) == "<p>s</p>");
}

TEST_CASE("sanitize: forbidden tags are never written, even when allowed") {
    SanitizeOptions o;
    for (const char* tag : {"script", "style", "svg", "math", "template", "noscript", "xmp", "plaintext", "base",
                            "meta", "link"})
        o.allowed_tags.insert(tag);
    o.allowed_attributes.insert("onclick");
    o.allowed_attributes.insert("srcdoc");
    CHECK(S("<script>alert(1)</script><style>p{}</style><svg><g></g></svg><p onclick=x srcdoc=y>x</p>", o) ==
          "<p>x</p>");
}

TEST_CASE("sanitize: a tag gives the tag with its content, a document all of it") {
    Document doc = Document::parse(
        "<html><body><div id=a onclick=x><p>one</p><script>x</script></div><p>two</p></body></html>");
    CHECK(doc.find(by(Tag::DIV))->sanitize() == "<div id=\"a\"><p>one</p></div>");
    CHECK(doc.sanitize() == "<div id=\"a\"><p>one</p></div><p>two</p>");
    CHECK(sanitize_html("").empty());
    CHECK(Document::parse("").sanitize().empty());
}

TEST_CASE("sanitize: an XML declaration does not make the page XML") {
    // parsed as XML, <p> would hold the <div>; a browser reads the result as HTML, where the div ends the p
    CHECK(S("<?xml version=\"1.0\"?><p>a<div>b</div>") == "<p>a</p><div>b</div>");
    CHECK(S("\xEF\xBB\xBF <?XML x?><p>a<div>b</div>") == "\xEF\xBB\xBF <p>a</p><div>b</div>");
}

TEST_CASE("sanitize: the README examples") {
    CHECK(S("<p onclick=\"steal()\">Hi <script>alert(1)</script></p>") == "<p>Hi </p>");
    CHECK(S("<p onclick=\"steal()\">Hi <script>alert(1)</script><a href=\"javascript:x()\">me</a></p>") ==
          "<p>Hi <a>me</a></p>");
    CHECK(S("<b onclick=\"x()\">bold</b>") == "<b>bold</b>");
    SanitizeOptions o;
    o.link_rel = "nofollow";
    CHECK(Document::parse("<a href=/x>x</a>", "https://example.com/post").sanitize(o) ==
          "<a href=\"https://example.com/x\" rel=\"nofollow\">x</a>");
}

TEST_CASE("sanitize: the fixture pages keep their text") {
    const std::pair<const char*, const char*> fixtures[] = {
        {"books/index.html", "https://books.toscrape.com/index.html"},
        {"books/category-mystery.html", "https://books.toscrape.com/catalogue/category/books/mystery_3/index.html"},
        {"books/product-light-in-the-attic.html", "https://books.toscrape.com/catalogue/a-light-in-the-attic_1000/"},
        {"quotes/page1.html", "https://quotes.toscrape.com/"},
        {"quotes/page2.html", "https://quotes.toscrape.com/page/2/"},
        {"quotes/author-einstein.html", "https://quotes.toscrape.com/author/Albert-Einstein/"},
        {"quotes/login.html", "https://quotes.toscrape.com/login"},
        {"quotes/tableful.html", "https://quotes.toscrape.com/tableful/"},
        {"quotes/tag-love.html", "https://quotes.toscrape.com/tag/love/"},
        {"webscraper/allinone.html", "https://webscraper.io/test-sites/e-commerce/allinone"},
        {"webscraper/laptops.html", "https://webscraper.io/test-sites/e-commerce/allinone/computers/laptops"},
        {"webscraper/pagination.html", "https://webscraper.io/test-sites/e-commerce/static"},
        {"webscraper/product-31.html", "https://webscraper.io/test-sites/e-commerce/allinone/product/31"},
        {"webscraper/tables.html", "https://webscraper.io/test-sites/tables"},
    };
    for (const auto& [path, url] : fixtures) {
        INFO(path);
        Document doc = Document::parse(test::read_file(std::string(FASTHTMLPARSER_TESTDATA) + "/" + path), url);
        std::string sanitized = doc.sanitize();
        // what a browser shows of the page is still there; only the text of buttons and other form controls is not
        auto body = doc.find(by(Tag::BODY));
        REQUIRE(body);
        std::string before = body->text().str();
        std::string after = html_to_text(sanitized);
        CHECK(static_cast<double>(after.size()) >= static_cast<double>(before.size()) * 0.8);
        check_safe(sanitized, path);
        CHECK(sanitize_html(sanitized) == sanitized);
    }
}

// ----- the differential check -----

TEST_CASE("sanitize: random markup gives only what is allowed, and a second pass changes nothing") {
    static const char* const pieces[] = {
        "<p>", "</p>", "<div class=\"a\">", "</div>", "<b>", "</b>", "<i>", "</i>", "<a href=\"/x\">",
        "<a href=\"javascript:alert(1)\">", "<a href=\"jav&#x09;ascript:1\">", "<a href=\"  JAVASCRIPT:1\">", "</a>",
        "<img src=x onerror=alert(1)>", "<img src=\"data:text/html,x\">", "<script>alert(1)</script>", "<script>",
        "</script>", "<style>b{}</style>", "<svg><a href=javascript:1>s</a></svg>",
        "<math><mi>x</mi><style><img src=x onerror=1></style></math>", "<table>", "<tr>", "<td>", "</td>",
        "</table>", "<ul>", "<li>", "</ul>", "<!--", "-->", "<!-- c -->", "<![CDATA[", "]]>", "<noscript>",
        "</noscript>", "<template>", "</template>", "<textarea>", "</textarea>", "<title>", "</title>", "<xmp>",
        "</xmp>", "<iframe src=x>", "</iframe>", "<form>", "<input value=\"x\">", "<select><option>o</select>",
        "<p title=\"", "\">", "'", "\"", "<", ">", "&", "&lt;", "&gt;", "&amp;", "&quot;", "&#60;", "&#x3c;", "text",
        " ", "\n", "<span style=\"color:red;background:url(x)\">", "<span style=\"x:expression(1)\">", "</span>",
        "<p onclick=\"x\">", "<div/>", "<br/>", "<x-y>", "</x-y>", "<!doctype html>", "<base href=x>",
        "<meta charset=x>", "<plaintext>", "<object data=x>", "</object>", "<a href=\"&#106;avascript:1\">",
        "<img srcset=\"a 1x, javascript:1 2x\">", "<p/onclick=1>", "<img/src=x/onerror=1>",
        "<a href=x id=a id=b ID=c>", "<IMG SRC=x ONERROR=1>", "</", "<!", "<?xml x?>", "<h1>", "</h1>",
        "<blockquote>", "</blockquote>", "<code>", "</code>",
    };
    constexpr std::size_t piece_count = sizeof(pieces) / sizeof(pieces[0]);
    std::mt19937 random(20261122);
    for (int n = 0; n < 3000; ++n) {
        std::string input;
        int count = 1 + static_cast<int>(random() % 24);
        for (int k = 0; k < count; ++k) input += pieces[random() % piece_count];
        std::string once = S(input);
        check_safe(once, input);
        INFO("not stable: " << input);
        REQUIRE(S(once) == once);
    }
}

// ----- hardening: linear time on hostile markup -----

TEST_CASE("sanitize: hostile markup is sanitized in linear time") {
    // Before 1.8.1 the .NET sanitizer looked through all the open elements at every block (6 s for 100,000 nested
    // divs, 1 MB).
    constexpr std::size_t many = 100'000;
    struct Hostile {
        const char* name;
        std::string html;
    };
    const Hostile hostile[] = {
        {"deep divs", repeat("<div>", many) + "text, with commas" + repeat("</div>", many)},
        {"deep divs with line breaks", repeat("<div>x<br>", many / 4) + repeat("</div>", many / 4)},
        {"deep headings", "<title>A title of the page here</title>" + repeat("<h2>", many) + "x" + repeat("</h2>", many)},
        {"deep bylines", repeat("<div class=\"author\">", many) + "x" + repeat("</div>", many)},
        {"deep articles", repeat("<article>", many / 4) + repeat("text of an article, long enough to count. ", 10) +
                              repeat("</article>", many / 4)},
        {"deep spans", repeat("<span>", many) + "x"},
        {"unclosed paragraphs", repeat("<p>a", many)},
        {"unclosed list items", "<ul>" + repeat("<li>a", many)},
        {"unclosed cells", repeat("<table><tr><td>a", many / 4)},
        {"cells out of tables", repeat("<p><td><div>a", many / 4)},
        {"many paragraphs",
         "<div>" + repeat("<div class=\"x\"><p>Some text, with commas, long enough to count as a paragraph.</p></div>",
                          many / 4) +
             "</div>"},
        {"unclosed fonts", repeat("<font>", many) + repeat("<p>a", many)},
    };
    for (const Hostile& h : hostile) {
        Document doc = Document::parse("<html><body>" + h.html + "</body></html>");
        auto start = std::chrono::steady_clock::now();
        std::string sanitized = doc.sanitize();
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        INFO(h.name << ": " << h.html.size() << " bytes in " << seconds << " s");
        // milliseconds when linear, well under the limit on a slow CI runner
        CHECK(seconds < 5.0);
        CHECK(sanitize_html(sanitized) == sanitized);
    }
}
