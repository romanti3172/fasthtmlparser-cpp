// Attributes and forms: the cases of the .NET CoreApiTests (Attributes) and FormTests. Where the .NET tests compare
// with AngleSharp's form submission, the expected fields are written out here (as the HTML standard and browsers
// submit them).

#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "fasthtmlparser/fasthtmlparser.hpp"
#include "test_util.hpp"

using namespace fasthtmlparser;

namespace {

std::string show(const std::vector<FormField>& fields) {
    std::string out;
    for (const auto& [name, value] : fields) {
        if (!out.empty()) out.push_back(' ');
        out += name + "=" + value;
    }
    return out;
}

std::string fields_of(std::string_view html) {
    Document doc = Document::parse(html);
    return show(doc.find(by(Tag::FORM))->form()->fields());
}

} // namespace

TEST_CASE("attributes: names, values, bodies") {
    Document doc =
        Document::parse(R"(<A HREF="/x?a=1&amp;b=2" Data-Id=5 title='It&#39;s' disabled ID=1 id=2 empty="">x</A>)");
    std::vector<TagAttribute> attributes = doc.find(by(Tag::A))->attributes();

    std::vector<std::string> names, values;
    for (const TagAttribute& a : attributes) {
        names.push_back(a.name.str());
        values.push_back(a.value.str());
    }
    CHECK(names == std::vector<std::string>{"href", "data-id", "title", "disabled", "id", "empty"});
    CHECK(values == std::vector<std::string>{"/x?a=1&b=2", "5", "It's", "", "1", ""});

    CHECK(attributes[0].body == "/x?a=1&amp;b=2");
    CHECK_FALSE(attributes[3].has_value);
    CHECK(attributes[5].has_value);
    CHECK(attributes[1].to_string() == R"(data-id="5")");
    CHECK(attributes[3].to_string() == "disabled");

    // a name already in lower case is a view of the page
    CHECK_FALSE(attributes[2].name.is_owned());
}

TEST_CASE("attributes: empty for non-elements") {
    Document doc = Document::parse("<!DOCTYPE html><!-- <b id=1> --><p>x</p>");
    CHECK(doc.find(by(Tag::DOCTYPE))->attributes().empty());
    CHECK(doc.find(by(Tag::COMMENT))->attributes().empty());
    CHECK(doc.find(by(Tag::P))->attributes().empty());
}

TEST_CASE("attributes: non-ASCII names in lower case") {
    Document doc = Document::parse(R"(<p ÄB=1 äb=2 ΣΑ=3>x</p>)");
    std::vector<TagAttribute> attributes = doc.find(by(Tag::P))->attributes();
    REQUIRE(attributes.size() == 2);
    CHECK(attributes[0].name == "äb");
    CHECK(attributes[0].value == "1");
    CHECK(attributes[1].name == "σα"); // char by char: no final sigma
}

TEST_CASE("form: action, method, enctype") {
    Document doc = Document::parse(R"(<form id="f" action="/login?next=%2F&amp;x=1" method="POST"><input name="a" value="1"></form>
<form><input name="b"></form>)",
                                   "https://example.com/account/page");
    std::vector<Form> forms = doc.forms();
    REQUIRE(forms.size() == 2);

    CHECK(forms[0].action() == "https://example.com/login?next=%2F&x=1");
    CHECK(forms[0].method() == "post");
    CHECK(forms[0].enctype() == "application/x-www-form-urlencoded");
    CHECK(forms[0].to_string() == "POST https://example.com/login?next=%2F&x=1");

    CHECK(forms[1].action() == "https://example.com/account/page");
    CHECK(forms[1].method() == "get");

    // a control gives its form
    CHECK(doc.find(by(Tag::INPUT))->form()->node() == forms[0].node());
    // no <body> in this page
    CHECK_FALSE(doc.find(by(Tag::BODY)).has_value());
}

TEST_CASE("form: method and enctype values") {
    Document doc = Document::parse(R"(<form method=" Dialog " enctype="MULTIPART/form-data"></form>
<form method="put" enctype="text/PLAIN"></form><form enctype="application/json"></form>)");
    std::vector<Form> forms = doc.forms();
    REQUIRE(forms.size() == 3);
    CHECK(forms[0].method() == "dialog");
    CHECK(forms[0].enctype() == "multipart/form-data");
    CHECK(forms[1].method() == "get");
    CHECK(forms[1].enctype() == "text/plain");
    CHECK(forms[2].enctype() == "application/x-www-form-urlencoded");
}

TEST_CASE("form: a tag outside every form has none") {
    Document doc = Document::parse("<div><p>x</p></div><form><span>y</span></form>");
    CHECK_FALSE(doc.find(by(Tag::P))->form().has_value());
    CHECK(doc.find(by(Tag::SPAN))->form()->node() == *doc.find(by(Tag::FORM)));
}

TEST_CASE("fields: ASP.NET postback") {
    Document doc = Document::parse(R"(<form method="post" action="./Default.aspx" id="form1">
  <input type="hidden" name="__VIEWSTATE" id="__VIEWSTATE" value="/wEPDwUK&#43;LTk=" />
  <input type="hidden" name="__EVENTVALIDATION" value="abc" />
  <input type="text" name="txtSearch" value="phone" />
  <input type="submit" name="btnSearch" value="Search" />
  <input type="submit" name="btnClear" value="Clear" />
</form>)",
                                   "https://example.com/app/Default.aspx");
    Form form = *doc.find(by(Tag::FORM))->form();
    CHECK(form.action() == "https://example.com/app/Default.aspx");

    CHECK(show(form.fields()) == "__VIEWSTATE=/wEPDwUK+LTk= __EVENTVALIDATION=abc txtSearch=phone");

    auto button = doc.find(by(Tag::INPUT).attr("name", "btnSearch"));
    CHECK(show(form.fields(button)) ==
          "__VIEWSTATE=/wEPDwUK+LTk= __EVENTVALIDATION=abc txtSearch=phone btnSearch=Search");
    CHECK(form_urlencoded(form.fields(button)) ==
          "__VIEWSTATE=%2FwEPDwUK%2BLTk%3D&__EVENTVALIDATION=abc&txtSearch=phone&btnSearch=Search");
}

TEST_CASE("fields: rules") {
    const char* html = R"(<form id="f">
  <input name="noValue"><input value="no name"><input name="off" disabled value="x">
  <input type="checkbox" name="c1" checked><input type="checkbox" name="c2" value="yes" checked>
  <input type="checkbox" name="c3" value="no">
  <input type="radio" name="r" value="1" checked><input type="radio" name="r" value="2" checked>
  <select name="s1"><option disabled>a<option value="b">B</select>
  <select name="s2"><option>a<option selected>  b  c  <option selected>d</select>
  <select name="s3" multiple><option selected>a<option>b<option selected value="c">C</select>
  <select name="s4" size="3"><option>a</select>
  <select name="s5"><optgroup disabled><option selected>a</optgroup></select>
  <textarea name="t">
line1
line2 &amp; more</textarea>
  <fieldset disabled><legend><input name="inLegend" value="1"></legend><input name="inFieldset" value="2"></fieldset>
  <input type="file" name="file"><input type="reset" name="reset"><button name="b">B</button>
</form>
<input name="outside" value="o" form="f"><input name="other" value="x" form="missing">)";
    CHECK(fields_of(html) == "noValue= c1=on c2=yes r=2 s1=b s2=d s3=a s3=c t=line1\r\nline2 & more inLegend=1 outside=o");

    // a control naming a missing form has none
    Document doc = Document::parse(html);
    CHECK_FALSE(doc.find(by(Tag::INPUT).attr("name", "other"))->form().has_value());
}

// The snippets the .NET tests check against AngleSharp: the fields without a submitter.
TEST_CASE("fields: snippets") {
    const std::vector<std::pair<std::string, std::string>> cases = {
        {R"(<form method="post"><input name="a" value="1"><input type="hidden" name="h" value="x&amp;y"><input name="sp" value="a b+c"></form>)",
         "a=1 h=x&y sp=a b+c"},
        {R"(<form method="post"><input type="checkbox" name="c" checked><input type="checkbox" name="c" value="2" checked><input type="checkbox" name="d"></form>)",
         "c=on c=2"},
        {R"(<form method="post"><input type="radio" name="r" value="1" checked><input type="radio" name="r" value="2"><input type="radio" name="q" value="x" checked><input type="radio" name="q" value="y" checked></form>)",
         "r=1 q=y"},
        {R"(<form method="post"><select name="s"><option>one<option>two</select><select name="t"><option value="1">x<option value="2" selected>y</select></form>)",
         "s=one t=2"},
        {R"(<form method="post"><select name="m" multiple><option selected>a<option>b<option selected>c</select><select name="e"></select></form>)",
         "m=a m=c"},
        {R"(<form method="post"><select name="d"><option disabled>a<option>b</select><select name="g"><optgroup label="x" disabled><option>a</optgroup><option>b</select></form>)",
         "d=b g=b"},
        {R"(<form method="post"><select name="z" size="4"><option>a<option>b</select><select name="w"><option selected disabled>a<option>b</select></form>)",
         ""},
        {"<form method=\"post\"><textarea name=\"t\">  first&lt;b&gt;</textarea><textarea name=\"u\">\nx\r\ny</textarea></form>",
         "t=  first<b> u=x\r\ny"},
        {R"(<form method="post"><fieldset disabled><input name="a" value="1"><legend><input name="b" value="2"></legend></fieldset><fieldset><input name="c" disabled value="3"><input name="d" value="4"></fieldset></form>)",
         "b=2 d=4"},
        {R"(<form method="post"><fieldset disabled><legend>t</legend><legend><input name="second" value="1"></legend></fieldset></form>)",
         ""},
        {R"(<form method="post"><input name="a" value="1" form="nowhere"><input name="b" value="2"></form>)", "b=2"},
        {R"(<form method="post"><input type="submit" name="s" value="Go"><input type="image" name="i"><input type="file" name="f"><button name="b" value="v">B</button><input type="reset" name="r" value="R"></form>)",
         ""},
        {R"(<form method="post"><input type="weird" name="w" value="v"><input name="ünï" value="значение"><input type="number" name="n" value="5"></form>)",
         "w=v ünï=значение n=5"},
    };
    for (const auto& [html, want] : cases) {
        CAPTURE(html);
        CHECK(fields_of("<!DOCTYPE html><html><body>" + html + "</body></html>") == want);
    }
}

// Each submitter of the snippet with buttons: only that one is sent.
TEST_CASE("fields: with a submitter") {
    Document doc = Document::parse(
        R"(<form method="post"><input type="submit" name="s" value="Go"><input type="image" name="i"><input type="file" name="f"><button name="b" value="v">B</button><input type="reset" name="r" value="R"><input type="image"><button type="button" name="x">X</button></form>)");
    Form form = doc.forms()[0];
    std::vector<std::string> got;
    for (const Node& c : form.controls()) got.push_back(show(form.fields(c)));
    CHECK(got == std::vector<std::string>{"s=Go", "i.x=0 i.y=0", "", "b=v", "", "x=0 y=0", ""});

    // a submitter of another form is not sent
    Document other = Document::parse(R"(<form><input name="a" value="1"></form><form><input type="submit" name="s"></form>)");
    std::vector<Form> forms = other.forms();
    CHECK(show(forms[0].fields(other.find(by(Tag::INPUT).attr("type", "submit")))) == "a=1");
}

// Where AngleSharp 1.x differs from the HTML standard and browsers, checked against the standard.
TEST_CASE("fields: as the standard says") {
    // value sanitization: text fields drop line breaks; email and url also trim whitespace
    CHECK(fields_of(R"(<form><input type="email" name="e" value="  a@b.c  "><input type="url" name="u" value=" http://x/ "><input name="t" value="a&#10;b"></form>)") ==
          "e=a@b.c u=http://x/ t=ab");

    // line breaks are sent as CR LF in every value, not only in a textarea
    CHECK(fields_of(R"(<form><input type="hidden" name="h" value="l1&#10;l2"></form>)") == "h=l1\r\nl2");

    // a control outside the form with form="id" belongs to it
    CHECK(fields_of(R"(<form id="f"><input name="in" value="1"></form><input name="out" value="2" form="f"><textarea name="ta" form="f">x</textarea>)") ==
          "in=1 out=2 ta=x");

    // an empty name is left out; so is an <input type=button>, which is never a submitter
    CHECK(fields_of(R"(<form><input name="" value="nameless"><input type="button" name="x" value="X"><input name="n" value="5"></form>)") ==
          "n=5");
}

TEST_CASE("fields: the login page") {
    std::string html = test::read_file(std::string(FASTHTMLPARSER_TESTDATA) + "/quotes/login.html");
    Document doc = Document::parse(html, "https://quotes.toscrape.com/login");
    Form form = *doc.find(by(Tag::FORM))->form();
    std::vector<FormField> fields = form.fields();
    std::vector<std::string> names;
    bool token = false;
    for (const auto& [name, value] : fields) {
        names.push_back(name);
        if (name == "csrf_token" && value.size() > 10) token = true;
    }
    CHECK(token);
    CHECK(names == std::vector<std::string>{"csrf_token", "username", "password"});
    CHECK(form.method() == "post");
    CHECK(form.action() == "https://quotes.toscrape.com/login");
}

TEST_CASE("form_urlencoded as a browser") {
    CHECK(form_urlencoded({{"a b", "x+y&z=1"}, {"ünï", "*-._~!"}}) == "a+b=x%2By%26z%3D1&%C3%BCn%C3%AF=*-._%7E%21");
    CHECK(form_urlencoded({}) == "");
    // a form inside a custom tag
    Document doc = Document::parse(R"(<my-form><form><input name="a"></form></my-form>)");
    CHECK(doc.find(by_name("my-form"))->forms().size() == 1);
}
