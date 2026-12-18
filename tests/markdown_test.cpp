// Markdown: the cases of the .NET MarkdownTests (what every kind of element gives, what is escaped, the options and
// the API) and MarkdownHardeningTests (linear time on hostile markup, broken and random pages).

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <random>
#include <string>
#include <vector>

#include "fasthtmlparser/fasthtmlparser.hpp"
#include "test_util.hpp"

namespace fs = std::filesystem;
using namespace fasthtmlparser;

namespace {

struct Case {
    const char* html;
    const char* expected;
};

// Converts_ParagraphsAndLineBreaks
const Case converts_paragraphs_and_line_breaks[] = {
    {"  lots   of\n\n spaces \r\n and\tnewlines  ",
     "lots of spaces and newlines"},
    {"<p>First</p><p>Second</p>",
     "First\n\nSecond"},
    {"<P class='a'>Upper</P><p>lower</p>",
     "Upper\n\nlower"},
    {"<p>a</p><p>&nbsp;</p><p>b</p>",
     "a\n\nb"},
    {"<div>One</div><div>Two</div><span>inline</span> <span>spans</span>",
     "One\n\nTwo\n\ninline spans"},
    {"Line one<br>Line two<BR/>Line three<br class='x'>Line four",
     "Line one  \nLine two  \nLine three  \nLine four"},
    {"a<br><br><br>b",
     "a\n\nb"},
    {"<p>a<br></p><p><br>b</p><br>c<br>",
     "a\n\nb\n\nc"},
    {"<div><div><div>deep</div></div></div><p></p><div> </div><section><article><header>H</header><footer>F</footer></article></section>",
     "deep\n\nH\n\nF"},
    {"<p>Text with <span>span</span><span>s</span> and <font>font</font>, <custom-el>custom</custom-el>.</p>",
     "Text with spans and font, custom."},
    {"one<hr>two<hr/>",
     "one\n\n---\n\ntwo\n\n---"},
    {"<h2>Title</h2>Body text",
     "## Title\n\nBody text"},
};

// Declarations_DoNotHideThePage
const Case declarations_do_not_hide_the_page[] = {
    {"<?xml version=\"1.0\"?><!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.0 Strict//EN\" \"x\"><html><head><title>t</title></head><body><h1>Head</h1><p>a <b>b</b></p></body></html>",
     "# Head\n\na **b**"},
    {"<?xml version=\"1.0\"?><urlset><url><loc>a</loc></url></urlset>",
     "a"},
    {"<html><head><![if !IE]><link rel=\"stylesheet\" href=\"a.css\"><![endif]><title>x</title></head><body><p>t</p><?php echo 1; ?><p>u</p></body></html>",
     "t\n\nu"},
};

// Converts_Headings
const Case converts_headings[] = {
    {"<h1>Title</h1><h2>Sub</h2><h6>Six</h6>text",
     "# Title\n\n## Sub\n\n###### Six\n\ntext"},
    {"<h1>a<br>b</h1>",
     "# a b"},
    {"<h2> spaced \n  out </h2>",
     "## spaced out"},
    {"<h2><b>x</b></h2>",
     "## **x**"},
    {"<h2>Heading with <a href=\"/a\">link</a> and <code>code</code></h2><h3></h3><h4>C #</h4>",
     "## Heading with [link](/a) and `code`\n\n#### C \\#"},
    {"<h3>1. Numbered # and - plain</h3>",
     "### 1. Numbered # and - plain"},
    {"<ul><li><h3>in li</h3></li></ul>",
     "- ### in li"},
    {"<a href=\"/h\"><h2>linked</h2></a>",
     "## [linked](/h)"},
    {"<h2><img src=\"i.png\" alt=\"img\"></h2>",
     "## ![img](i.png)"},
    {"<h2><div>block</div><p>inside</p></h2>after",
     "## block inside\n\nafter"},
    {"<h7>seven</h7>",
     "seven"},
};

// Converts_Emphasis
const Case converts_emphasis[] = {
    {"Hello <b>bold</b>, <strong>strong</strong>, <i>italic</i>, <em>em</em>",
     "Hello **bold**, **strong**, *italic*, *em*"},
    {"<b>bold <i>both</i></b> <i>a</i><b>b</b> <b>a</b> <b>b</b> <b><b>x</b></b>",
     "**bold *both*** *a***b** **a** **b** **x**"},
    {"<p><b> bold </b>text<b>a</b><b>b</b> <i></i><b><i>both</i></b></p>",
     "**bold** text**ab** ***both***"},
    {"foo<b> bar </b>baz <b>  </b>x<b><br></b>y",
     "foo **bar** baz x  \ny"},
    {"<em>a<p>b</p>c</em>",
     "*a*\n\n*b*\n\n*c*"},
    {"in<b>tra</b>word",
     "in**tra**word"},
    {"<q>q</q> <s>s</s> <strike>strike</strike> <del>del</del> <ins>ins</ins> <u>u</u> <mark>mark</mark> <small>small</small> <var>v</var> <cite>c</cite> <abbr title=\"t\">abbr</abbr>",
     "\"q\" ~~s~~ ~~strike~~ ~~del~~ ins u mark small *v* *c* abbr"},
    {"H<sub>2</sub>O x<sup>2</sup>",
     "H<sub>2</sub>O x<sup>2</sup>"},
};

// Converts_EmphasisNextToPunctuation
const Case converts_emphasis_next_to_punctuation[] = {
    {"<b>Note:</b> text and <b>Note:</b>text",
     "**Note:** text and **Note:**<!---->text"},
    {"foo<b>:</b>bar <b>a</b>b",
     "foo<!---->**:**<!---->bar **a**b"},
    {"text<b>(bold)</b> and x<b><a href=\"/u\">link</a></b>y",
     "text<!---->**(bold)** and x<!---->**[link](/u)**<!---->y"},
    {"这是<b>「重点」</b>内容",
     "这是<!---->**「重点」**<!---->内容"},
    {"<b>foo:</b><i>bar</i> <b><i>x!</i></b>y a<del>(b)</del>c",
     "**foo:**<!---->*bar* ***x!***<!---->y a<!---->~~(b)~~<!---->c"},
    {"<p>start <b>\"quoted\"</b> end. <b>!</b> <i>(x)</i>.</p><p><b>(at start)</b>z</p>",
     "start **\"quoted\"** end. **!** *(x)*.\n\n**(at start)**<!---->z"},
    {"x<b><code>c</code></b>y",
     "x<!---->**`c`**<!---->y"},
};

// Converts_Links
const Case converts_links[] = {
    {"<a href=\"https://example.com/a?b=1&amp;c=2\" title=\"The title\">link</a>.",
     "[link](https://example.com/a?b=1&c=2 \"The title\")."},
    {"<a>no href</a> <a href=\"\">empty</a> <a href=\"#\">hash</a> <a href=\"#frag\">frag</a> <a href=\"javascript:void(0)\">js</a> <a href=\"mailto:a@b.c\">mail</a>",
     "no href empty hash [frag](#frag) js [mail](mailto:a@b.c)"},
    {"<a href=\"/a b/c(d)\">spaces</a> <a href=\"/x)\">paren</a>",
     "[spaces](/a%20b/c(d)) [paren](/x%29)"},
    {"<a href=\"x\"><img src=\"i.png\" alt=\"a\"></a> <a href=\"outer\">out <a href=\"inner\">in</a></a> <a href=\"x\"></a>",
     "[![a](i.png)](x) [out in](outer)"},
    {"<a href=\"/t\" title='say \"hi\" \\ there'>t</a>",
     "[t](/t \"say \\\"hi\\\" \\\\ there\")"},
    {"Hello!<a href=\"/x\">link</a>",
     "Hello\\![link](/x)"},
    {"<a href=\"/u\">a ] b [ c</a>",
     "[a \\] b \\[ c](/u)"},
    {"<a href=\"/u\"> spaced </a>text",
     "[spaced](/u) text"},
    {"<a href=\"/card\"><div><h3>Card title</h3><p>Card text</p></div></a>",
     "### [Card title](/card)\n\n[Card text](/card)"},
};

// Converts_Images
const Case converts_images[] = {
    {"<img src=\"/i.png\" alt=\"An [alt] text\" title=\"T\">",
     "![An \\[alt\\] text](/i.png \"T\")"},
    {"<img src=\"a.png\" alt=\"line\nbreak\"> x <a href=\"/l\"><img src=\"b.png\"></a>",
     "![line break](a.png) x [![](b.png)](/l)"},
    {"<img data-src=\"lazy.jpg\" src=\"data:image/gif;base64,AAAA\"> <img src=\"data:image/gif;base64,AAAA\"><img alt=\"no src\">",
     "![](lazy.jpg)"},
    {"<img src=\"spacer.gif\" data-lazy-src=\"real.jpg\" alt=\"x\"> <img data-original=\"o.jpg\">",
     "![x](real.jpg) ![](o.jpg)"},
    {"<picture><source srcset=\"a.webp\"><img src=\"a.jpg\" alt=\"pic\"></picture>",
     "![pic](a.jpg)"},
    {"<figure><img src=\"f.png\" alt=\"fig\"><figcaption>Caption</figcaption></figure>",
     "![fig](f.png)\n\nCaption"},
};

// Converts_Lists
const Case converts_lists[] = {
    {"<ul><li>one</li><li>two<ul><li>nested a</li><li>nested b</li></ul></li><li><p>para one</p><p>para two</p></li></ul><ol start=\"3\"><li>three</li><li>four</li></ol>",
     "- one\n- two\n  - nested a\n  - nested b\n- para one\n\n  para two\n\n3. three\n4. four"},
    {"<ul><li></li><li>a</li><li><ul><li>only nested</li></ul></li><li><p>p1</p></li><li><p>p2</p></li></ul>",
     "- a\n- - only nested\n- p1\n- p2"},
    {"<ol><li>1</li><li>2</li><li>3</li><li>4</li><li>5</li><li>6</li><li>7</li><li>8</li><li>9</li><li>ten<ul><li>nested</li></ul></li></ol>",
     "1. 1\n2. 2\n3. 3\n4. 4\n5. 5\n6. 6\n7. 7\n8. 8\n9. 9\n10. ten\n    - nested"},
    {"<ol start=\"0\"><li>zero</li></ol>",
     "0. zero"},
    {"<ul><li>item<ul><li>nested</li></ul>text after</li><li>next</li></ul><p>after list</p>",
     "- item\n  - nested\n\n  text after\n- next\n\nafter list"},
    {"<ol><li><p>Loose one</p><p>More</p></li><li>Two<ol><li>Sub<ul><li>Leaf</li></ul></li></ol></li></ol>",
     "1. Loose one\n\n   More\n2. Two\n   1. Sub\n      - Leaf"},
    {"<ul><li>a</li></ul><ul><li>b</li></ul><ul><li>c</li></ul>",
     "- a\n\n* b\n\n- c"},
    {"<ol><li>a</li></ol><ol><li>b</li></ol>",
     "1. a\n\n1) b"},
    {"<ul><li>a</li></ul><ol><li>b</li></ol><ul><li>c</li></ul><p>x</p><ul><li>d</li></ul>",
     "- a\n\n1. b\n\n- c\n\nx\n\n- d"},
    {"<ul><li>a<ul><li>n1</li></ul></li><li><ul><li>n2</li></ul></li></ul>",
     "- a\n  - n1\n- - n2"},
    {"<ul><li><input type=\"checkbox\" checked> done</li><li><input type=checkbox>todo</li><li>plain <input type=\"checkbox\"></li></ul>",
     "- [x] done\n- [ ] todo\n- plain"},
    {"<li>outside</li><menu><li>menu</li></menu>",
     "- outside\n\n- menu"},
    {"<ul><li>1. x</li><li># x</li><li>- x</li></ul>",
     "- 1\\. x\n- \\# x\n- \\- x"},
    {"<ul><li>[ ] not a task</li><li>x [x] y</li></ul><p>[ ] plain</p>",
     "- \\[ ] not a task\n- x \\[x] y\n\n[ ] plain"},
    {"<dl><dt>Term</dt><dd>Definition</dd><dt>Other</dt><dd>One</dd><dd>Two</dd></dl>",
     "Term\n: Definition\n\nOther\n: One\n: Two"},
    {"<ul><li><dl><dt>T</dt><dd>D</dd></dl></li></ul><dl><dt>alone</dt></dl>",
     "- T\n  : D\n\nalone"},
};

// Converts_Quotes
const Case converts_quotes[] = {
    {"<blockquote><p>Quote one</p><p>Quote two</p><ul><li>item</li></ul></blockquote>after",
     "> Quote one\n>\n> Quote two\n>\n> - item\n\nafter"},
    {"<blockquote>one<blockquote>two<blockquote>three</blockquote></blockquote><h2>H</h2></blockquote>",
     "> one\n>\n> > two\n> >\n> > > three\n>\n> ## H"},
    {"<ul><li>a<blockquote><ul><li>deep</li></ul><p>para</p></blockquote></li></ul>",
     "- a\n\n  > - deep\n  >\n  > para"},
    {"<blockquote>&gt; x<br>y</blockquote>",
     "> \\> x  \n> y"},
};

// Converts_Code
const Case converts_code[] = {
    {"Text <code>a `b` c</code> and <kbd>Ctrl</kbd> <samp>out</samp> <tt>tt</tt>",
     "Text ``a `b` c`` and `Ctrl` `out` `tt`"},
    {"x<code></code>y <code> </code> <code>a\nb</code> <a href=\"/u\"><code>in link</code></a>",
     "xy `a b` [`in link`](/u)"},
    {"<code>`tick`</code>",
     "`` `tick` ``"},
    {"<code>&lt;b&gt; *not* _md_ &amp;amp; <i>tags</i> gone</code>",
     "`<b> *not* _md_ &amp; tags gone`"},
    {"<pre><code class=\"language-csharp\">var x = 1;\nif (x &lt; 2) { }\n</code></pre>",
     "```csharp\nvar x = 1;\nif (x < 2) { }\n```"},
    {"<pre>\nfirst\n  second\n\nfourth</pre>",
     "```\nfirst\n  second\n\nfourth\n```"},
    {"<pre>a<br>b ``` c</pre>",
     "````\na\nb ``` c\n````"},
    {"<pre class=\"lang-js\">let x;</pre><pre class=\"brush language-&quot;x\">y</pre>",
     "```js\nlet x;\n```\n\n```\ny\n```"},
    {"<pre><code class=\"hljs language-python\"><span class=\"kw\">def</span> f(): <span>pass</span></code></pre>",
     "```python\ndef f(): pass\n```"},
    {"<blockquote><pre>line1\n\nline3</pre></blockquote><ul><li><pre>in li</pre></li></ul>",
     "> ```\n> line1\n>\n> line3\n> ```\n\n- ```\n  in li\n  ```"},
    {"<pre>one\r\ntwo\rthree</pre>",
     "```\none\ntwo\nthree\n```"},
    {"<pre></pre><pre>  \n </pre>x<xmp><b>raw</b></xmp>",
     "x\n\n```\n<b>raw</b>\n```"},
};

// Converts_Tables
const Case converts_tables[] = {
    {"<table><thead><tr><th>Name</th><th>Price</th></tr></thead><tbody><tr><td>Tea</td><td>1 | 2</td></tr><tr><td colspan=\"2\">wide</td></tr></tbody></table>",
     "| Name | Price |\n| --- | --- |\n| Tea | 1 \\| 2 |\n| wide |  |"},
    {"<table><tr><th>A</th><th>B</th></tr><tr><td>1</td><td>2</td></tr></table>",
     "| A | B |\n| --- | --- |\n| 1 | 2 |"},
    {"<table><tr><td>a</td><td>b</td></tr><tr><td>c</td><td>d</td></tr></table>",
     "|  |  |\n| --- | --- |\n| a | b |\n| c | d |"},
    {"<table><tr><th>UPC</th><td>a897</td></tr><tr><th>Type</th><td>Books</td></tr></table>",
     "|  |  |\n| --- | --- |\n| UPC | a897 |\n| Type | Books |"},
    {"<table><caption>The <b>caption</b></caption><thead><tr><td>h1</td><td>h2</td><td>h3</td></tr></thead><tr><td><b>bold</b> <a href=\"/l\">link</a></td><td><code>a|b</code><br>line2</td><td><ul><li>x</li><li>y</li></ul></td></tr><tr><td></td><td><p>p1</p><p>p2</p></td></tr><tfoot><tr><td>f</td></tr></tfoot></table>",
     "The **caption**\n\n| h1 | h2 | h3 |\n| --- | --- | --- |\n| **bold** [link](/l) | `a\\|b`<br>line2 | - x<br>- y |\n|  | p1<br>p2 |  |\n| f |  |  |"},
    {"<table><tr><td rowspan=\"2\">A</td><td>B</td></tr><tr><td>C</td></tr><tr><td>D</td><td>E</td></tr></table>",
     "|  |  |\n| --- | --- |\n| A | B |\n|  | C |\n| D | E |"},
    {"<table><tr><th rowspan=\"2\">Name</th><th colspan=\"2\">Size</th></tr><tr><th>W</th><th>H</th></tr><tr><td>Box</td><td>1</td><td>2</td></tr></table>",
     "| Name | Size |  |\n| --- | --- | --- |\n|  | W | H |\n| Box | 1 | 2 |"},
    {"<table><td>x</td><td>y</td><tr><td>1</td><td>2</td><td>3</td></tr></table>",
     "|  |  |  |\n| --- | --- | --- |\n| x | y |  |\n| 1 | 2 | 3 |"},
    {"<table><tr><td>A<td>B<tr><td>C<td>D</table>after",
     "|  |  |\n| --- | --- |\n| A | B |\n| C | D |\n\nafter"},
    {"<b><table><tr><th>a</th><th>b</th></tr><tr><td>1</td><td>2</td></tr></table></b>text",
     "| **a** | **b** |\n| --- | --- |\n| **1** | **2** |\n\ntext"},
    {"<ol><li>one<pre>code\n  indented</pre></li><li>two<blockquote>quote</blockquote></li><li><table><tr><th>h1</th><th>h2</th></tr><tr><td>1</td><td>2</td></tr></table></li></ol>",
     "1. one\n\n   ```\n   code\n     indented\n   ```\n2. two\n\n   > quote\n3. | h1 | h2 |\n   | --- | --- |\n   | 1 | 2 |"},
    {"<table><tr><th>a</th><th>b</th></tr><tr><td><h3>H</h3><blockquote>q</blockquote><pre>c d</pre><hr>x</td><td>text <div>div</div> more</td></tr></table>",
     "| a | b |\n| --- | --- |\n| H<br>q<br>`c d`<br>x | text<br>div<br>more |"},
};

// Converts_LayoutTables
const Case converts_layout_tables[] = {
    {"<table><tr><td>only</td></tr><tr><td>column</td></tr></table>",
     "only\n\ncolumn"},
    {"<table><tr><td><p>left block</p></td><td><div>right block</div></td></tr></table>",
     "left block\n\nright block"},
    {"<table role=\"presentation\"><tr><td>a</td><td>b</td></tr><tr><td>c</td><td>d</td></tr></table>",
     "a\n\nb\n\nc\n\nd"},
    {"<table><tr><td><table><tr><td>inner 1</td><td>inner 2</td></tr><tr><td>x</td><td>y</td></tr></table></td><td><h2>Side</h2><p>layout</p></td></tr></table>",
     "|  |  |\n| --- | --- |\n| inner 1 | inner 2 |\n| x | y |\n\n## Side\n\nlayout"},
    {"<td>cell outside</td><tr><td>row outside</td></tr>",
     "cell outside\n\nrow outside"},
    {"<table></table><table><tr></tr></table>x",
     "x"},
};

// Converts_Escapes
const Case converts_escapes[] = {
    {"<p>snake_case and _private and 2 * 3 and *star* and [1] and [x](y) and a < b and AT&amp;T &amp;copy; `code` ~approx ~~strike~~</p>",
     "snake_case and \\_private and 2 * 3 and \\*star\\* and [1] and [x\\](y) and a < b and AT&T \\&copy; \\`code\\` ~approx \\~\\~strike\\~\\~"},
    {"<p>C:\\path\\to and a\\*b and foo_ and _foo_bar_ and __init__ and * and **bold** and a*b*c</p>",
     "C:\\path\\to and a\\\\\\*b and foo\\_ and \\_foo_bar\\_ and \\_\\_init\\_\\_ and * and \\*\\*bold\\*\\* and a\\*b\\*c"},
    {"<p>[link]: http://x</p>",
     "[link\\]: http://x"},
    {"<p>![img](x) and &lt;div&gt; and &amp;amp; and 1) one</p>",
     "![img\\](x) and \\<div> and \\&amp; and 1) one"},
    {"<p>&lt;b&gt; &#42;star&#42; a&nbsp;b &#95;x&#95; &lt;3 &lt;/p&gt;</p>",
     "\\<b> \\*star\\* a b \\_x\\_ <3 \\</p>"},
    {"<p>http://example.com/a_b_c?x=1&y=2</p>",
     "http://example.com/a_b_c?x=1&y=2"},
    {"<p># not heading</p><p>- not list</p><p>1. not ordered</p><p>> not quote</p><p>+ plus</p><p>---</p><p>2024. Year</p>",
     "\\# not heading\n\n\\- not list\n\n1\\. not ordered\n\n\\> not quote\n\n\\+ plus\n\n\\---\n\n2024\\. Year"},
    {"<p>-5</p><p>- 5</p><p>+1</p><p>#hashtag</p><p>####### seven</p><p>12) x</p><p>1234567890. ten digits</p>",
     "-5\n\n\\- 5\n\n+1\n\n#hashtag\n\n####### seven\n\n12\\) x\n\n1234567890. ten digits"},
    {"<p>===</p><p>a | b</p><p>---|---</p><p>~~~</p><p>a ~ b</p>",
     "\\===\n\na | b\n\n\\---|---\n\n\\~\\~\\~\n\na ~ b"},
    {"a<br>- b<br>===<br>1. c<br>| - | - |",
     "a  \n\\- b  \n\\===  \n1\\. c  \n\\| - | - |"},
};

// Converts_OnlyWhatABrowserShows
const Case converts_only_what_a_browser_shows[] = {
    {"<html><head><title>T</title><meta charset=\"utf-8\"><style>p{}</style></head><body><select><option>opt</option></select><textarea>ta</textarea><svg><text>svg</text></svg><button>Button</button> <label>Label</label><template><p>t</p></template><noscript>ns</noscript><iframe>if</iframe>end</body></html>",
     "Button Labelend"},
    {"<div>One</div><script>var a = \"<p>no</p>\";</script><style>p > b {}</style><!-- <b>c</b> -->Two",
     "One\n\nTwo"},
    {"text <!-- c --> more</span> stray <span>unclosed",
     "text more stray unclosed"},
    {"<!DOCTYPE html><p>after doctype</p>",
     "after doctype"},
    {"<script>var first = 1;</script><style>p{}</style><title>T</title>the first tag of a page is not asked for",
     "the first tag of a page is not asked for"},
};

template <std::size_t N>
void check_cases(const Case (&cases)[N], bool also_document = false) {
    for (const Case& c : cases) {
        INFO("html: " << std::string(c.html));
        CHECK(html_to_markdown(c.html) == std::string(c.expected));
        if (also_document) CHECK(Document::parse(c.html).markdown() == std::string(c.expected));
    }
}

std::string repeat(std::string_view s, std::size_t count) {
    std::string out;
    out.reserve(s.size() * count);
    for (std::size_t i = 0; i < count; ++i) out += s;
    return out;
}

std::vector<std::string> split(const std::string& s, std::string_view separators) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || separators.find(s[i]) != std::string_view::npos) {
            parts.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    return parts;
}

bool ends_with(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

std::string replace_all(std::string s, std::string_view from, std::string_view to) {
    for (std::size_t i = s.find(from); i != std::string::npos; i = s.find(from, i + to.size())) s.replace(i, from.size(), to);
    return s;
}

} // namespace

TEST_CASE("markdown: paragraphs and line breaks") { check_cases(converts_paragraphs_and_line_breaks); }
TEST_CASE("markdown: declarations do not hide the page") { check_cases(declarations_do_not_hide_the_page, true); }
TEST_CASE("markdown: headings") { check_cases(converts_headings); }
TEST_CASE("markdown: emphasis") { check_cases(converts_emphasis); }
TEST_CASE("markdown: emphasis next to punctuation") { check_cases(converts_emphasis_next_to_punctuation); }
TEST_CASE("markdown: links") { check_cases(converts_links); }
TEST_CASE("markdown: images") { check_cases(converts_images); }
TEST_CASE("markdown: lists") { check_cases(converts_lists); }
TEST_CASE("markdown: quotes") { check_cases(converts_quotes); }
TEST_CASE("markdown: code") { check_cases(converts_code); }
TEST_CASE("markdown: tables") { check_cases(converts_tables); }
TEST_CASE("markdown: layout tables") { check_cases(converts_layout_tables); }
TEST_CASE("markdown: escapes") { check_cases(converts_escapes); }
TEST_CASE("markdown: only what a browser shows") { check_cases(converts_only_what_a_browser_shows); }

// ----- the API -----

TEST_CASE("markdown: of a tag is the tag with its content") {
    Document doc = Document::parse(R"(<div id="d"><h2>Title</h2><p>Some <a href="/x">link</a> and <img src="i.png" alt="pic"></p>
<ul><li>a</li><li>b</li></ul>
<table><tr><th>k</th><th>v</th></tr><tr><td>1</td><td>2</td></tr></table><br></div>)");

    CHECK(doc.find(by(Tag::H2))->markdown() == "## Title");
    CHECK(doc.find(by(Tag::A))->markdown() == "[link](/x)");
    CHECK(doc.find(by(Tag::IMG))->markdown() == "![pic](i.png)");
    CHECK(doc.find(by(Tag::P))->markdown() == "Some [link](/x) and ![pic](i.png)");
    CHECK(doc.find(by(Tag::UL))->markdown() == "- a\n- b");
    CHECK(doc.find_all(by(Tag::LI)).back().markdown() == "- b");
    CHECK(doc.find(by(Tag::TABLE))->markdown() == "| k | v |\n| --- | --- |\n| 1 | 2 |");
    CHECK(doc.find_all(by(Tag::TD)).back().markdown() == "2");
    CHECK(doc.find(by(Tag::BR))->markdown() == "");

    // the document is the sum of its parts
    CHECK(doc.find(by(Tag::DIV))->markdown() == doc.markdown());
    CHECK(doc.markdown().starts_with("## Title\n\nSome [link](/x)"));
}

TEST_CASE("markdown: of nothing") {
    CHECK(html_to_markdown("") == "");
    CHECK(html_to_markdown("<br/>") == "");
    CHECK(html_to_markdown(" \n ") == "");
    CHECK(html_to_markdown("<!-- only a comment -->") == "");
    CHECK(Document::parse("").markdown() == "");
    CHECK(Document().markdown() == "");
    CHECK(Document::parse("<p><!-- c --></p>").find(by(Tag::COMMENT))->markdown() == "");
}

TEST_CASE("markdown: links and images are absolute when the page has a URL") {
    const std::string html = "<a href='/a?x=1&amp;y=2'>root</a> <a href='b.html'>relative</a> <img src='i.png'> "
                             "<a href='https://other.example/x'>other</a> <a href='#top'>top</a> <a href='#'>none</a>";

    Document doc = Document::parse(html, "https://example.com/dir/page.html");
    CHECK(doc.markdown() ==
          "[root](https://example.com/a?x=1&y=2) [relative](https://example.com/dir/b.html) "
          "![](https://example.com/dir/i.png) [other](https://other.example/x) "
          "[top](https://example.com/dir/page.html#top) none");

    // the same addresses as href() / src()
    std::string markdown = doc.markdown();
    std::vector<Node> anchors = doc.find_all(by(Tag::A));
    for (std::size_t i = 0; i < 4; ++i) CHECK(markdown.find("](" + anchors[i].href() + ")") != std::string::npos);
    CHECK(markdown.find("![](" + doc.find(by(Tag::IMG))->src() + ")") != std::string::npos);

    // without a page URL the addresses stay as written
    CHECK(html_to_markdown(html) ==
          "[root](/a?x=1&y=2) [relative](b.html) ![](i.png) [other](https://other.example/x) [top](#top) none");
}

// A link that is a plain path is made absolute by putting it after the address of the site or of the folder, any
// other one as href() resolves it: both ways have to give the same address for every link and every page URL.
TEST_CASE("markdown: links are the addresses of href()") {
    const char* pages[] = {
        "https://example.com", "https://example.com/", "https://example.com/dir/page.html", "https://example.com/dir/",
        "https://example.com/a/b/c?q=1#frag", "http://EXAMPLE.com:8080/Dir/Page",
        "https://example.com/caf%C3%A9/my%20page.html", "https://example.com/dir/(x)/page",
        "https://user@example.com/a/", "file:///C:/dir/page.html", "about:blank", "not a url", "",
    };
    const char* links[] = {
        "b.html", "/a/b", "a/b/c.html?x=1&y=2#top", "/", "/a/", "a", "a.b.c/d-e_f~g", "/search?q=a+b,c;d", "x#f",
        "/a?b#c", "page-2.html", "catalogue/category/books_1/index.html",
        "media/cache/2c/da/2cdad67c44b002e7ead0cc35693c0e8b.jpg",
        // not plain paths: these are resolved as href() resolves them
        "../up.html", "./here.html", "a/../b", "a/./b", "/a/.hidden", "a//b", "//other.example/x", "?q=1", "#top", "a.",
        "a./b", "a?", "a#", "a%20b", "a b", "a:b", "mailto:x@y.z", "tel:+1-234", "HTTPS://Other.example/X",
        "ftp://f.example/a", "/a\\b", "\xC3\xA9", "a(b)c", "a.?b", "a.#b", "/a/b/", "A/B", "0", "~user/x", "a=b", "a&b",
        "-a", "_a", ".a", "..a",
    };
    constexpr std::size_t count = std::size(links);

    for (const char* page : pages) {
        std::string html;
        for (const char* link : links) html += std::string("<a href=\"") + link + "\">x</a> <img src=\"" + link + "\">\n";

        Document doc = Document::parse(html, page);
        std::vector<std::string> lines = split(doc.markdown(), " \n");
        std::vector<Node> anchors = doc.find_all(by(Tag::A));
        std::vector<Node> images = doc.find_all(by(Tag::IMG));
        REQUIRE(lines.size() == 2 * count);

        for (std::size_t i = 0; i < count; ++i) {
            INFO(links[i] << " on " << page);
            // an address is written with "%20" for a space and without unpaired parentheses
            std::string href = replace_all(replace_all(anchors[i].href(), " ", "%20"), "\\", "%5C");
            std::string src = replace_all(replace_all(images[i].src(), " ", "%20"), "\\", "%5C");
            CHECK(lines[2 * i] == "[x](" + href + ")");
            CHECK(lines[2 * i + 1] == "![](" + src + ")");
        }
    }
}

TEST_CASE("markdown: href() resolves links as .NET") {
    // what net/url refuses or writes otherwise, and System.Uri resolves (the results of the .NET version)
    struct Link {
        const char* href;
        const char* expected;
    };
    const Link cases[] = {
        {"jav&#x09;ascript:alert(1)", "https://example.com/catalog/jav\tascript:alert(1)"},
        {"&#14; javascript:alert(1)", "https://example.com/catalog/\x0E javascript:alert(1)"},
        {"java script:alert(1)", "https://example.com/catalog/java script:alert(1)"},
        {"a b:c", "https://example.com/catalog/a b:c"},
        {"1a:b", "https://example.com/catalog/1a:b"},
        {"a%09b", "https://example.com/catalog/a%09b"},
        {"/a b/c(d)", "https://example.com/a b/c(d)"},
        {"/a b(c)!*", "https://example.com/a b(c)!*"},
        {"/p q[1]", "https://example.com/p q[1]"},
        {"/a%5B1%5D", "https://example.com/a%5B1%5D"},
        {"/a\\b?x\\y#z\\w", "https://example.com/a/b?x\\y#z\\w"},
        {"..\\up", "https://example.com/up"},
        {"a%5Cb", "https://example.com/catalog/a%5Cb"},
        {"http://x.com/a&#x09;b", "http://x.com/a\tb"},
    };
    for (const Link& l : cases) {
        Document doc = Document::parse(std::string("<a href=\"") + l.href + "\">x</a>",
                                       "https://Example.com:443/catalog/page-1.html?sort=asc#top");
        INFO(l.href);
        CHECK(doc.find(by(Tag::A))->href() == l.expected);
    }
}

TEST_CASE("markdown: options") {
    Document doc = Document::parse(R"(<p>See <a href="/a" title="t">the <b>link</b></a> and <img src="i.png" alt="pic">.</p><a href="/c"><img src="c.png"></a>)");

    CHECK(doc.markdown() == "See [the **link**](/a \"t\") and ![pic](i.png).\n\n[![](c.png)](/c)");
    CHECK(doc.markdown({.links = false}) == "See the **link** and ![pic](i.png).\n\n![](c.png)");
    CHECK(doc.markdown({.images = false}) == "See [the **link**](/a \"t\") and .");
    CHECK(doc.markdown({.links = false, .images = false}) == "See the **link** and .");
    CHECK(doc.find(by(Tag::P))->markdown({.links = false, .images = false}) == "See the **link** and .");
    CHECK(html_to_markdown("<a href=x>y</a>", {.links = false}) == "y");
}

TEST_CASE("markdown: of the head is empty, but a title asked for gives its text") {
    Document doc = Document::parse("<html><head><title>The &amp; title</title><script>var x;</script></head><body><p>body</p></body></html>");
    CHECK(doc.markdown() == "body");
    CHECK(doc.find(by(Tag::HEAD))->markdown() == "");
    CHECK(doc.find(by(Tag::TITLE))->markdown() == "The & title");
}

TEST_CASE("markdown: of a document read in place") {
    std::string buffer = "junk<h1>Title</h1><p>text &amp; more</p>junk";
    Document doc = Document::parse_view(std::string_view(buffer).substr(4, buffer.size() - 8));
    CHECK(doc.markdown() == "# Title\n\ntext & more");
}

TEST_CASE("markdown: chars above U+FFFF read as .NET reads them") {
    // an emoji is punctuation next to "**" (its surrogates are), and no letter next to "_"
    CHECK(html_to_markdown("x<b>\xF0\x9F\x98\x80</b>y") == "x<!---->**\xF0\x9F\x98\x80**<!---->y");
    CHECK(html_to_markdown("a_\xF0\x9F\x98\x80") == "a\\_\xF0\x9F\x98\x80");
    CHECK(html_to_markdown("<p>\xC3\xA9_\xC3\xA9 \xE6\x97\xA5_\xE6\x9C\xAC</p>") == "\xC3\xA9_\xC3\xA9 \xE6\x97\xA5_\xE6\x9C\xAC");
}

// ----- hardening: linear time and a result in proportion to the page on hostile markup -----

TEST_CASE("markdown: hostile markup is converted in linear time") {
    constexpr std::size_t many = 100'000;
    struct Hostile {
        const char* name;
        std::string html;
    };
    std::string growing = "<table>";
    for (int n = 1; n <= 400; ++n) growing += "<tr>" + repeat("<td>a", static_cast<std::size_t>(n));
    growing += "</table>";

    const Hostile hostile[] = {
        {"deep quotes", repeat("<blockquote>", many) + "x" + repeat("</blockquote>", many)},
        {"deep lists", repeat("<ul><li>", many) + "x"},
        {"deep lists with text", repeat("<ol start=999999999><li>a", many)},
        {"deep definitions", repeat("<dl><dd>a", many)},
        {"deep bold", repeat("<b>", many) + "x" + repeat("</b>", many)},
        {"deep divs", repeat("<div>", many) + "x" + repeat("</div>", many)},
        {"headings in headings", repeat("<h1>", many) + "x"},
        {"pairs over many blocks", "<b><i><del><q><sub><sup><a href=x>" + repeat("<p>a</p>", many)},
        {"unclosed links", repeat("<a href=x>y", many)},
        {"line breaks", repeat("<br>", many) + "x" + repeat("<p><br>a<br></p>", many)},
        {"stray end tags", repeat("</div></p></b>", many)},
        {"special chars", repeat("&amp;*_[]`<~|\\#-+>1.", many)},
        {"special chars at block starts", repeat("<p># - + > 1. ===</p><li>---</li>", many)},
        {"code spans", repeat("<code>`</code><code>a|b</code>", many)},
        {"long runs of backticks",
         "<code>" + repeat("`", many) + "</code><pre>" + repeat("`", many) + "\n" + repeat("`\n", many) + "</pre>"},
        {"pre in pre", repeat("<pre>", many) + "x"},
        {"a table per cell", repeat("<table><tr><td>", many / 4) + "x"},
        {"many rows", "<table>" + repeat("<tr><td>a<td>b", many) + "</table>"},
        {"wide cells", repeat("<table><tr><td colspan=1000>a<td>b</table>", many / 10)},
        {"wide and tall cells",
         "<table><tr>" + repeat("<td rowspan=65534 colspan=1000>a", 50) + repeat("<tr><td>c", many) + "</table>"},
        {"a tall cell in every row", "<table>" + repeat("<tr><td rowspan=65534>a<td>b", many / 10) + "</table>"},
        {"rows of growing width", growing},
        {"lists in cells", "<table><tr><td>a<td>" + repeat("<ul><li>x", many / 10) + "</table>"},
        {"captions", "<table>" + repeat("<caption>c</caption>", many) + "<tr><td>a<td>b</table>"},
        {"images", repeat("<img src='a b(c' alt='[x]' title='\"t\"'>", many)},
        {"long attribute values",
         "<a href=\"" + repeat("a(", many) + "\" title=\"" + repeat("\"\\", many) + "\">x</a>"},
    };

    for (const Hostile& h : hostile) {
        Document doc = Document::parse(h.html);
        // milliseconds when linear; both conversions are timed
        auto start = std::chrono::steady_clock::now();
        std::string markdown = doc.markdown();
        std::string again = doc.markdown();
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        INFO(h.name << ": " << h.html.size() << " bytes of HTML gave " << markdown.size() << " of Markdown in "
                    << seconds << " s");
        CHECK(seconds < 5.0);
        // what a page can grow by most is the prefix of nested quotes and lists, at most 64 chars before every line
        CHECK(markdown.size() <= 40 * h.html.size() + 4096);
        CHECK(markdown == again);
    }
}

TEST_CASE("markdown: deep nesting is indented up to a limit") {
    // 40 lists in each other: the first 32 are indented by two chars each, the rest stay at that depth
    std::vector<std::string> lines = split(html_to_markdown(repeat("<ul><li>level", 40)), "\n");
    REQUIRE(lines.size() == 40);
    CHECK(lines[0] == "- level");
    CHECK(lines[31] == std::string(62, ' ') + "- level");
    CHECK(lines[32] == std::string(64, ' ') + "level");
    CHECK(lines[39] == std::string(64, ' ') + "level");

    // lists numbered from 999,999,999: eleven chars each, so five of them fit
    std::string wide = html_to_markdown(repeat("<ol start=999999999><li>n", 8) + repeat("<br>line", 3));
    for (const std::string& line : split(wide, "\n")) CHECK(line.size() <= 64 + 16);
    CHECK(wide.find(std::string(44, ' ') + "999999999. n") != std::string::npos);
}

TEST_CASE("markdown: hostile markup keeps its text") {
    // what is too deep to be indented or too wide to be a table is still there
    CHECK(html_to_markdown(repeat("<blockquote><ul><li>", 5000) + "the text").find("the text") != std::string::npos);
    CHECK(html_to_markdown(repeat("<table><tr><td colspan=1000>a<td>b</table>", 5000) + "the text").find("the text") !=
          std::string::npos);

    std::string wide =
        html_to_markdown("<table><tr>" + repeat("<td rowspan=65534 colspan=1000>a", 50) + repeat("<tr><td>cell", 1000) + "</table>");
    std::size_t cells = 0;
    for (std::size_t i = wide.find("cell"); i != std::string::npos; i = wide.find("cell", i + 4)) ++cells;
    CHECK(cells == 1000);
}

TEST_CASE("markdown: a page cut anywhere is converted") {
    // a page that was not loaded to its end, cut inside a tag, an attribute, an entity, a table
    for (const char* dir : {"books", "quotes", "webscraper"}) {
        for (const auto& entry : fs::directory_iterator(fs::path(FASTHTMLPARSER_TESTDATA) / dir)) {
            std::string html = test::read_file(entry.path().string());
            std::mt19937 random(static_cast<unsigned>(html.size()));
            for (int n = 0; n < 60; ++n) {
                std::string cut = html.substr(0, std::uniform_int_distribution<std::size_t>(0, html.size() - 1)(random));
                std::string markdown = html_to_markdown(cut);
                INFO(entry.path().string() << " cut at " << cut.size());
                CHECK_FALSE((markdown.starts_with('\n') || markdown.ends_with('\n') || markdown.ends_with(' ')));
            }
        }
    }
}

TEST_CASE("markdown: random markup is converted") {
    const char* pieces[] = {
        "<div>", "</div>", "<p>", "</p>", "<h1>", "</h1>", "<h3>", "</h3>", "<blockquote>", "</blockquote>",
        "<ul>", "</ul>", "<ol>", "</ol>", "<li>", "</li>", "<dl>", "<dt>", "<dd>", "</dl>", "<pre>", "</pre>", "<hr>",
        "<br>", "<b>", "</b>", "<i>", "</i>", "<del>", "</del>", "<a href=\"/u\">", "<a href='x y(z'>", "</a>",
        "<code>", "</code>", "<span>", "</span>", "<q>", "</q>", "<sub>", "</sub>", "<img src=\"i.png\" alt=\"a]b\">",
        "<input type=checkbox>", "<table>", "</table>", "<tr>", "</tr>", "<td>", "</td>", "<th>",
        "<td colspan=3 rowspan=2>", "<caption>", "<thead>", "</thead>", "<script>", "</script>", "<!-- c -->",
        "<svg>", "</svg>", "<x-y>", "</x-y>", "<", ">", "</", "<a href=", "text", " ", "\n", "word ", "1. ", "- ",
        "# ", "> ", "*", "_", "`", "[x]", "(y)", "|", "~~", "\\", "&amp;", "&lt;b&gt;", "&#42;", "&nbsp;", "---",
        "\xC3\xA9", "\xE6\x97\xA5\xE6\x9C\xAC", "\xF0\x9F\x98\x80",
    };
    std::mt19937 random(20261120);
    std::uniform_int_distribution<std::size_t> piece(0, std::size(pieces) - 1);
    std::uniform_int_distribution<int> length(1, 79);

    for (int n = 0; n < 4000; ++n) {
        std::string source;
        for (int i = length(random); i > 0; --i) source += pieces[piece(random)];

        Document doc = Document::parse(source);
        std::string markdown = doc.markdown();
        INFO(source);

        // no line break at the ends, no line that ends with a space other than the two of a line break
        bool in_code = markdown.find("```") != std::string::npos; // the lines of a code block are as written
        bool ok = !(markdown.starts_with('\n') || markdown.ends_with('\n') || markdown.ends_with(' '));
        for (const std::string& line : split(markdown, "\n")) {
            if (in_code) break;
            if (ends_with(line, " ") && !ends_with(line, "  ")) ok = false;
            if (ends_with(line, "   ")) ok = false;
        }
        CHECK(ok);

        // every tag gives the same Markdown again
        for (std::size_t i = 0; i < std::min<std::size_t>(5, doc.size()); ++i)
            CHECK(doc.node(i).markdown() == doc.node(i).markdown());
    }
}
