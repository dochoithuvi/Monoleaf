// Host tests for the Monoleaf OPDS parser (business/reader/monoleaf_opds_feed.cc).
// Build and run: tools/run_opds_tests.sh
#include "business/reader/monoleaf_opds_feed.h"
#include "business/reader/monoleaf_opds_defaults.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace ml_opds;

static int g_failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                 \
        }                                                                 \
    } while (0)
#define CHECK_EQ(a, b)                                                                         \
    do {                                                                                       \
        const std::string _a = (a), _b = (b);                                                  \
        if (_a != _b) {                                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n  got:      [%s]\n  expected: [%s]\n", __FILE__, __LINE__, #a, \
                         _a.c_str(), _b.c_str());                                              \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (0)

// Calibre-Web (cps/templates/index.xml + feed.xml), rendered.
static const char* kCalibreWebIndex = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <icon>/static/favicon.ico</icon>
  <id>urn:uuid:2853dacf-ed79-42f5-8e8a-a7bb3d1ae6a2</id>
  <link rel="self" href="/opds" type="application/atom+xml;profile=opds-catalog;kind=navigation"/>
  <link rel="start" title="Start" href="/opds" type="application/atom+xml;profile=opds-catalog;kind=navigation"/>
  <link rel="search" href="/opds/osd" type="application/opensearchdescription+xml"/>
  <link type="application/atom+xml" rel="search" title="Search" href="/opds/search/{searchTerms}" />
  <title>Calibre-Web</title>
  <author><name>Calibre-Web</name><uri>https://github.com/janeczku/calibre-web</uri></author>
  <entry>
    <title>Alphabetical Books</title>
    <link href="/opds/books" type="application/atom+xml;profile=opds-catalog"/>
    <id>/opds/books</id>
    <content type="text">Books sorted alphabetically</content>
  </entry>
  <entry>
    <title>Recently added Books</title>
    <link href="/opds/new" type="application/atom+xml;profile=opds-catalog"/>
    <id>/opds/new</id>
    <content type="text">The latest Books</content>
  </entry>
</feed>)";

static const char* kCalibreWebBooks = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom" xmlns:dc="http://purl.org/dc/terms/" xmlns:dcterms="http://purl.org/dc/terms/">
  <id>urn:uuid:2853dacf-ed79-42f5-8e8a-a7bb3d1ae6a2</id>
  <link rel="self" href="/opds/new?" type="application/atom+xml;profile=opds-catalog;type=feed;kind=navigation"/>
  <link rel="start" href="/opds" type="application/atom+xml;profile=opds-catalog;type=feed;kind=navigation"/>
  <link rel="up" href="/opds" type="application/atom+xml;profile=opds-catalog;type=feed;kind=navigation"/>
  <link rel="next" title="Next" href="/opds/new?offset=60" type="application/atom+xml;profile=opds-catalog;type=feed;kind=navigation"/>
  <title>Calibre-Web</title>
  <entry>
    <title>The Daily &amp; Weekly News: 2026-12-18</title>
    <id>urn:uuid:0001</id>
    <author><name>calibre</name></author>
    <dcterms:language>eng</dcterms:language>
    <content type="xhtml"><div xmlns="http://www.w3.org/1999/xhtml">
      TAGS: News<br/>
      <p>Today&#8217;s headlines &mdash; caf&#xE9; edition.</p>
    </div></content>
    <link type="image/jpeg" href="/opds/cover/12" rel="http://opds-spec.org/image"/>
    <link rel="http://opds-spec.org/acquisition" href="/opds/download/12/pdf/" length="100" title="PDF" type="application/pdf"/>
    <link rel="http://opds-spec.org/acquisition" href="/opds/download/12/epub/" length="200" title="EPUB" type="application/epub+zip"/>
  </entry>
  <entry>
    <title>Only Kindle</title>
    <author><name>A. Writer</name></author>
    <author><name>B. Writer</name></author>
    <author><name>C. Writer</name></author>
    <link rel="http://opds-spec.org/acquisition" href="/opds/download/13/azw3/" type="application/x-mobi8-ebook"/>
  </entry>
</feed>)";

// Calibre content server: namespaced elements, navigation links with type=feed, html content.
static const char* kCalibreServer = R"(<?xml version='1.0' encoding='utf-8'?>
<atom:feed xmlns:atom="http://www.w3.org/2005/Atom" xmlns:dc="http://purl.org/dc/terms/" xmlns:opds="http://opds-spec.org/2010/catalog">
  <atom:id>calibre-all:title</atom:id>
  <atom:title>Books sorted by title</atom:title>
  <atom:link rel="search" title="Search" type="application/atom+xml" href="/opds/search/{searchTerms}"/>
  <atom:link rel="next" title="Next" type="application/atom+xml;type=feed;profile=opds-catalog" href="/opds/navcatalog/4f6e6577?offset=25"/>
  <atom:link rel="previous" type="application/atom+xml;type=feed;profile=opds-catalog" href="/opds/navcatalog/4f6e6577?offset=0"/>
  <atom:entry>
    <atom:title>By Author</atom:title>
    <atom:content type="text">97 authors</atom:content>
    <atom:link type="application/atom+xml;type=feed;profile=opds-catalog" href="/opds/navcatalog/4f617574686f7273"/>
  </atom:entry>
  <atom:entry>
    <atom:title>Mo&#x1F600;by Dick</atom:title>
    <atom:author><atom:name>Herman Melville</atom:name></atom:author>
    <atom:content type="html">&lt;div&gt;SERIES: Classics&lt;br/&gt;&lt;p&gt;Call me &lt;i&gt;Ishmael&lt;/i&gt;.&lt;/p&gt;&lt;/div&gt;</atom:content>
    <atom:link type="application/epub+zip" href="/get/epub/2/calibre" rel="http://opds-spec.org/acquisition"/>
    <atom:link type="text/plain" href="/get/txt/2/calibre" rel="http://opds-spec.org/acquisition"/>
  </atom:entry>
</atom:feed>)";

// Project Gutenberg style: base URL with a path, relative links, subsection book entries,
// open-access acquisition, opensearch description only.
static const char* kGutenberg = R"(<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE feed>
<!-- a comment with <entry> inside -->
<feed xmlns="http://www.w3.org/2005/Atom" xmlns:opensearch="http://a9.com/-/spec/opensearch/1.1/">
<title>Books: dickens (sorted by popularity)</title>
<link rel="search" type="application/opensearchdescription+xml" href="../../catalog/osd-books.xml"/>
<link rel="next" type="application/atom+xml;profile=opds-catalog" href="?query=dickens&amp;start_index=26"/>
<entry>
<title>A Christmas Carol</title>
<content type="text">Charles Dickens</content>
<link type="application/atom+xml;profile=opds-catalog" rel="subsection" href="/ebooks/46.opds"/>
<link type="image/png" rel="http://opds-spec.org/image/thumbnail" href="/cache/46.png"/>
</entry>
<entry>
<title><![CDATA[Oliver Twist <special>]]></title>
<link type="application/epub+zip" rel="http://opds-spec.org/acquisition/open-access" href="46.epub3.images" title="EPUB3"/>
<link type="application/epub+zip" rel="http://opds-spec.org/acquisition/buy" href="https://store.example/46"/>
</entry>
<entry><title>Sample only</title>
<link type="application/epub+zip" rel="http://opds-spec.org/acquisition/sample" href="/sample.epub"/></entry>
</feed>)";

static const char* kOpenSearch = R"(<?xml version="1.0" encoding="UTF-8"?>
<OpenSearchDescription xmlns="http://a9.com/-/spec/opensearch/1.1/">
   <Url type="text/html" template="/search?q={searchTerms}"/>
   <Url type="application/atom+xml;profile=opds-catalog" template="search.opds/?query={searchTerms}&amp;start={startIndex?}"/>
</OpenSearchDescription>)";

static void TestCalibreWeb() {
    Feed f;
    std::string err;
    CHECK(ParseFeed(kCalibreWebIndex, "http://192.168.1.20:8083/opds", f, &err));
    CHECK_EQ(f.title, "Calibre-Web");
    CHECK(f.entries.size() == 2);
    CHECK_EQ(f.entries[0].title, "Alphabetical Books");
    CHECK_EQ(f.entries[0].nav_href, "http://192.168.1.20:8083/opds/books");
    CHECK_EQ(f.entries[0].summary, "Books sorted alphabetically");
    CHECK(f.entries[0].acq_href.empty());
    CHECK_EQ(f.search_template, "http://192.168.1.20:8083/opds/search/{searchTerms}");
    CHECK_EQ(f.search_description, "http://192.168.1.20:8083/opds/osd");
    CHECK_EQ(BuildSearchUrl(f.search_template, " Le Petit Prince "),
             "http://192.168.1.20:8083/opds/search/Le%20Petit%20Prince");

    CHECK(ParseFeed(kCalibreWebBooks, "http://192.168.1.20:8083/opds/new", f, &err));
    CHECK(f.entries.size() == 2);
    const Entry& news = f.entries[0];
    CHECK_EQ(news.title, "The Daily & Weekly News: 2026-12-18");
    CHECK_EQ(news.author, "calibre");
    CHECK_EQ(news.acq_href, "http://192.168.1.20:8083/opds/download/12/epub/");
    CHECK(news.format == Format::Epub);
    CHECK_EQ(news.formats, "PDF \xC2\xB7 EPUB");
    CHECK_EQ(news.summary, "TAGS: News Today\xE2\x80\x99s headlines \xE2\x80\x94 caf\xC3\xA9 edition.");
    CHECK(news.nav_href.empty());
    CHECK_EQ(f.next, "http://192.168.1.20:8083/opds/new?offset=60");
    const Entry& kindle = f.entries[1];
    CHECK(kindle.unsupported_only);
    CHECK(kindle.acq_href.empty());
    CHECK_EQ(kindle.formats, "AZW3");
    CHECK_EQ(kindle.author, "A. Writer et al.");
}

static void TestCalibreServer() {
    Feed f;
    CHECK(ParseFeed(kCalibreServer, "http://nas.local:8080/opds/navcatalog/4f6e6577", f));
    CHECK_EQ(f.title, "Books sorted by title");
    CHECK(f.entries.size() == 2);
    CHECK_EQ(f.entries[0].nav_href, "http://nas.local:8080/opds/navcatalog/4f617574686f7273");
    CHECK_EQ(f.entries[0].summary, "97 authors");
    const Entry& b = f.entries[1];
    CHECK_EQ(b.title, "Mo\xF0\x9F\x98\x80" "by Dick");
    CHECK_EQ(b.author, "Herman Melville");
    CHECK_EQ(b.summary, "SERIES: Classics Call me Ishmael .");
    CHECK_EQ(b.acq_href, "http://nas.local:8080/get/epub/2/calibre");
    CHECK_EQ(b.formats, "EPUB \xC2\xB7 TXT");
    CHECK_EQ(f.next, "http://nas.local:8080/opds/navcatalog/4f6e6577?offset=25");
    CHECK_EQ(f.previous, "http://nas.local:8080/opds/navcatalog/4f6e6577?offset=0");
    CHECK_EQ(f.search_template, "http://nas.local:8080/opds/search/{searchTerms}");
}

static void TestGutenberg() {
    Feed f;
    const std::string base = "https://m.gutenberg.org/ebooks/search.opds/?query=dickens";
    CHECK(ParseFeed(kGutenberg, base, f));
    CHECK(f.entries.size() == 2);  // the sample-only entry offers nothing to open or browse
    CHECK_EQ(f.entries[0].nav_href, "https://m.gutenberg.org/ebooks/46.opds");
    CHECK_EQ(f.entries[0].summary, "Charles Dickens");
    CHECK_EQ(f.entries[1].title, "Oliver Twist <special>");
    CHECK_EQ(f.entries[1].acq_href, "https://m.gutenberg.org/ebooks/search.opds/46.epub3.images");
    CHECK_EQ(f.next, "https://m.gutenberg.org/ebooks/search.opds/?query=dickens&start_index=26");
    CHECK_EQ(f.search_description, "https://m.gutenberg.org/catalog/osd-books.xml");
    const std::string tmpl = ParseOpenSearch(kOpenSearch, "https://m.gutenberg.org/ebooks/");
    CHECK_EQ(tmpl, "https://m.gutenberg.org/ebooks/search.opds/?query={searchTerms}&start={startIndex?}");
    CHECK_EQ(BuildSearchUrl(tmpl, "Tolstoï & co"),
             "https://m.gutenberg.org/ebooks/search.opds/?query=Tolsto%C3%AF%20%26%20co&start=");
}

// Custom servers (e.g. a site's own /api/opds): links without rel, vague types, extension only.
static const char* kLooseLinks = R"(<feed xmlns="http://www.w3.org/2005/Atom">
<title>Kho sách</title>
<entry><title>Sách 1</title><author><name>Tác giả</name></author>
  <link type="application/epub+zip" href="/api/books/1/download"/></entry>
<entry><title>Sách 2</title>
  <link rel="http://opds-spec.org/acquisition" type="application/octet-stream" href="/files/sach-2.epub?sig=a%2Fb"/></entry>
<entry><title>Sách 3</title>
  <link rel="enclosure" type="application/x-epub+zip" href="/files/3"/>
  <link rel="http://opds-spec.org/acquisition" type="application/pdf" href="/files/3.pdf"/></entry>
<entry><title>Sách 4</title>
  <link rel="http://opds-spec.org/acquisition" type="application/kepub+zip" href="/files/4.kepub.epub"/>
  <link rel="http://opds-spec.org/acquisition" type="text/plain" href="/files/4.txt"/></entry>
<entry><title>Cover only</title><link rel="http://opds-spec.org/image" type="image/jpeg" href="/c.jpg"/>
  <link type="application/atom+xml;profile=opds-catalog" href="/api/opds/books/5"/></entry>
</feed>)";

static void TestLooseLinks() {
    Feed f;
    CHECK(ParseFeed(kLooseLinks, "https://khosach.example/api/opds", f));
    CHECK(f.entries.size() == 5);
    CHECK_EQ(f.entries[0].acq_href, "https://khosach.example/api/books/1/download");
    CHECK(f.entries[0].format == Format::Epub);
    CHECK_EQ(f.entries[0].author, "Tác giả");
    CHECK_EQ(f.entries[1].acq_href, "https://khosach.example/files/sach-2.epub?sig=a%2Fb");
    CHECK(f.entries[1].format == Format::Epub);
    CHECK_EQ(f.entries[2].acq_href, "https://khosach.example/files/3");
    CHECK_EQ(f.entries[2].formats, "EPUB \xC2\xB7 PDF");
    CHECK(f.entries[3].format == Format::Epub);  // KEPUB beats TXT
    CHECK_EQ(f.entries[3].acq_href, "https://khosach.example/files/4.kepub.epub");
    CHECK_EQ(f.entries[4].nav_href, "https://khosach.example/api/opds/books/5");
    CHECK(f.entries[4].acq_href.empty());
}

static void TestErrors() {
    Feed f;
    std::string err;
    CHECK(!ParseFeed("<!DOCTYPE html><html><body>Login</body></html>", "http://x/", f, &err));
    CHECK(err.find("web page") != std::string::npos);
    CHECK(!ParseFeed(R"({"metadata":{"title":"x"}})", "http://x/", f, &err));
    CHECK(err.find("OPDS 2.0") != std::string::npos);
    CHECK(!ParseFeed("", "http://x/", f, &err));
    CHECK(!ParseFeed("<rss><channel/></rss>", "http://x/", f, &err));
    // Truncated feed: keeps what was complete, never crashes.
    CHECK(ParseFeed("<feed><entry><title>A</title><link href=\"/a\" type=\"application/atom+xml\"/></entry><entry><title>B",
                    "http://x/", f, &err));
    CHECK(f.entries.size() >= 1);
    CHECK_EQ(f.entries[0].nav_href, "http://x/a");
    // Unbalanced junk inside an entry.
    CHECK(ParseFeed("<feed><entry><title>T</title><content type='xhtml'><div><p>unclosed</div></content>"
                    "<link rel='http://opds-spec.org/acquisition' type='application/epub+zip' href='b.epub'/></entry></feed>",
                    "http://x/dir/", f, &err));
}

static void TestUrls() {
    const std::string base = "http://a/b/c/d;p?q";
    // RFC 3986 section 5.4.1 normal examples.
    CHECK_EQ(ResolveUrl(base, "g"), "http://a/b/c/g");
    CHECK_EQ(ResolveUrl(base, "./g"), "http://a/b/c/g");
    CHECK_EQ(ResolveUrl(base, "g/"), "http://a/b/c/g/");
    CHECK_EQ(ResolveUrl(base, "/g"), "http://a/g");
    CHECK_EQ(ResolveUrl(base, "//g"), "http://g/");
    CHECK_EQ(ResolveUrl(base, "?y"), "http://a/b/c/d;p?y");
    CHECK_EQ(ResolveUrl(base, "g?y"), "http://a/b/c/g?y");
    CHECK_EQ(ResolveUrl(base, "#s"), "http://a/b/c/d;p?q");
    CHECK_EQ(ResolveUrl(base, ""), "http://a/b/c/d;p?q");
    CHECK_EQ(ResolveUrl(base, "."), "http://a/b/c/");
    CHECK_EQ(ResolveUrl(base, ".."), "http://a/b/");
    CHECK_EQ(ResolveUrl(base, "../g"), "http://a/b/g");
    CHECK_EQ(ResolveUrl(base, "../../g"), "http://a/g");
    CHECK_EQ(ResolveUrl(base, "../../../g"), "http://a/g");
    CHECK_EQ(ResolveUrl("http://h:8080", "opds"), "http://h:8080/opds");
    CHECK_EQ(ResolveUrl("http://h/x", "https://other/y z.epub"), "https://other/y%20z.epub");
    CHECK_EQ(ResolveUrl("http://h/", "/Book%20One.epub"), "http://h/Book%20One.epub");
    CHECK_EQ(ResolveUrl("http://h/", "/Café.epub"), "http://h/Caf%C3%A9.epub");
    CHECK_EQ(UrlOrigin("HTTP://Nas.Local:80/opds"), "http://nas.local");
    CHECK_EQ(UrlOrigin("https://u:p@host:8443/x"), "https://host:8443");
    CHECK(UrlOrigin("http://a/") != UrlOrigin("http://a:8080/"));
    CHECK_EQ(Base64("reader:pa\xC3\xA9ss"), "cmVhZGVyOnBhw6lzcw==");
    CHECK_EQ(Base64("ab"), "YWI=");
    CHECK_EQ(Base64(""), "");
}

static void TestFileNames() {
    // Content-Disposition (Calibre / Calibre-Web), UTF-8 via RFC 5987 wins over the ASCII fallback.
    CHECK_EQ(DownloadFileName("attachment; filename=\"Moby Dick - Herman Melville.epub\"", "http://h/get/epub/2", "x",
                              "y", Format::Epub),
             "Moby Dick - Herman Melville.epub");
    CHECK_EQ(DownloadFileName("attachment; filename=\"Cafe.epub\"; filename*=UTF-8''Caf%C3%A9%20Society.epub",
                              "http://h/1", "x", "", Format::Epub),
             "Caf\xC3\xA9 Society.epub");
    // No header: URL segment with the right extension.
    CHECK_EQ(DownloadFileName("", "http://h/files/The%20Times%20-%202026-12-18.epub", "x", "", Format::Epub),
             "The Times - 2026-12-18.epub");
    // URL without an extension: title and author, sanitized for FAT.
    CHECK_EQ(DownloadFileName("", "http://h/opds/download/12/epub/", "News: Today?", "calibre", Format::Epub),
             "News_ Today_ - calibre.epub");
    // Path traversal and hidden names are neutralised.
    CHECK_EQ(DownloadFileName("attachment; filename=\"../../system/.config.epub\"", "http://h/", "x", "", Format::Epub),
             "config.epub");
    CHECK_EQ(DownloadFileName("attachment; filename=\"notes\"", "http://h/", "x", "", Format::Text), "notes.txt");
    CHECK_EQ(DownloadFileName("", "http://h/", "", "", Format::Epub), "Book.epub");
    // Same inputs, same name: a new download replaces the previous file.
    CHECK_EQ(DownloadFileName("", "http://h/opds/download/12/epub/", "Daily", "calibre", Format::Epub),
             DownloadFileName("", "http://h/opds/download/12/epub/", "Daily", "calibre", Format::Epub));
    // Long names are cut on a UTF-8 boundary and keep the extension.
    std::string long_title;
    for (int i = 0; i < 80; ++i) {
        long_title += "\xE1\xBB\x87";  // "ệ", 3 bytes
    }
    const std::string name = DownloadFileName("", "http://h/", long_title, "", Format::Epub);
    CHECK(name.size() <= 155);
    CHECK(name.size() > 5 && name.compare(name.size() - 5, 5, ".epub") == 0);
    CHECK((static_cast<unsigned char>(name[name.size() - 6]) & 0xC0) != 0xC0);
}

static void TestEntities() {
    CHECK_EQ(DecodeEntities("a &amp;amp; b"), "a &amp; b");
    CHECK_EQ(DecodeEntities("&#0;&#xD800;&#x110000;"), "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD");
    CHECK_EQ(DecodeEntities("AT&T &unknown; &"), "AT&T &unknown; &");
    CHECK_EQ(DecodeEntities("&lt;b&gt;"), "<b>");
}

static void TestAuth() {
    // RFC 1321 test suite.
    CHECK_EQ(Md5Hex(""), "d41d8cd98f00b204e9800998ecf8427e");
    CHECK_EQ(Md5Hex("abc"), "900150983cd24fb0d6963f7d28e17f72");
    CHECK_EQ(Md5Hex("message digest"), "f96b697d7cb7938d525a2f31aaf161d0");
    CHECK_EQ(Md5Hex("12345678901234567890123456789012345678901234567890123456789012345678901234567890"),
             "57edf4a22be3c955ac49da2e2107b67a");
    // RFC 2617 section 3.5 example.
    const std::string challenge =
        "Digest realm=\"testrealm@host.com\", qop=\"auth,auth-int\", "
        "nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\", opaque=\"5ccc069c403ebaf9f0171e9517f40e41\"";
    const std::string header = DigestAuthorization(challenge, "Mufasa", "Circle Of Life", "GET",
                                                   "http://www.nowhere.org/dir/index.html", "0a4f113b");
    CHECK(header.find("response=\"6629fae49393a05397450978507c4ef1\"") != std::string::npos);
    CHECK(header.find("uri=\"/dir/index.html\"") != std::string::npos);
    CHECK(header.find("opaque=\"5ccc069c403ebaf9f0171e9517f40e41\"") != std::string::npos);
    CHECK(header.find("qop=auth, nc=00000001, cnonce=\"0a4f113b\"") != std::string::npos);
    // Calibre: several schemes in one header, query string in the uri.
    CHECK(DigestAuthorization("Basic realm=\"calibre\", Digest realm=\"calibre\", nonce=\"n\", qop=\"auth\"", "u", "p",
                              "GET", "http://h:8080/opds/search?query=a", "c")
              .find("uri=\"/opds/search?query=a\"") != std::string::npos);
    CHECK(DigestAuthorization("Basic realm=\"x\"", "u", "p", "GET", "http://h/", "c").empty());
    CHECK(DigestAuthorization("Digest realm=\"x\", nonce=\"n\", algorithm=SHA-256", "u", "p", "GET", "http://h/", "c").empty());
}

static void TestLimits() {
    std::string big = "<feed>";
    for (int i = 0; i < 1000; ++i) {
        big += "<entry><title>B</title><link href='/b' type='application/atom+xml'/></entry>";
    }
    big += "</feed>";
    Feed f;
    CHECK(ParseFeed(big, "http://h/", f));
    CHECK(f.entries.size() == kMaxEntries);
    std::string long_summary = "<feed><entry><title>T</title><summary>";
    for (int i = 0; i < 400; ++i) {
        long_summary += "word ";
    }
    long_summary += "</summary><link href='/t' type='application/atom+xml'/></entry></feed>";
    CHECK(ParseFeed(long_summary, "http://h/", f));
    CHECK(f.entries[0].summary.size() <= kMaxSummaryBytes);
}

// Every prefix and a byte-flipped copy of each fixture: no crash, no sanitizer report.
static void TestRobustness() {
    const char* fixtures[] = {kCalibreWebIndex, kCalibreWebBooks, kCalibreServer, kGutenberg, kOpenSearch};
    unsigned seed = 1;
    for (const char* fixture : fixtures) {
        const std::string xml(fixture);
        for (size_t n = 0; n <= xml.size(); ++n) {
            Feed f;
            ParseFeed(std::string_view(xml.data(), n), "http://h/a/", f);
            (void)ParseOpenSearch(std::string_view(xml.data(), n), "http://h/");
        }
        for (int round = 0; round < 300; ++round) {
            std::string mutated = xml;
            for (int k = 0; k < 8; ++k) {
                seed = seed * 1103515245u + 12345u;
                mutated[(seed >> 8) % mutated.size()] = "<>&;\"'/=\x80#x"[(seed >> 20) % 11];
            }
            Feed f;
            ParseFeed(mutated, "http://h/a/", f);
            for (const auto& e : f.entries) {
                (void)DownloadFileName("attachment; filename*=" + e.title, e.acq_href, e.title, e.author, Format::Epub);
            }
        }
    }
}

static void TestDefaultCatalogs() {
    std::vector<OpdsCatalog> fresh;
    OpdsAppendDefaultCatalogs(fresh);
    CHECK(fresh.size() == 2);
    CHECK_EQ(fresh[0].name, "Project Gutenberg");
    CHECK_EQ(fresh[1].name, "Unglue.it");
    std::vector<OpdsCatalog> old = {
        {"ManyBooks", "https://manybooks.net/opds/", {}, {}},
        {"Mine", "https://manybooks.net/opds/", {}, {}},
        {"ManyBooks", "https://manybooks.net/opds/", "login", "secret"},
        {"ManyBooks", "https://example.org/opds/", {}, {}}
    };
    OpdsMigrateCatalogs(old, 1);
    CHECK(old.size() == 3);
    CHECK_EQ(old[0].name, "Mine");
    CHECK_EQ(old[1].password, "secret");
    CHECK_EQ(old[2].url, "https://example.org/opds/");
    std::vector<OpdsCatalog> empty;
    OpdsMigrateCatalogs(empty, 1);
    CHECK(empty.empty());
    OpdsMigrateCatalogs(empty, 0);
    CHECK(empty.size() == 2);
    empty.push_back({"ManyBooks", "https://manybooks.net/opds/", {}, {}});
    OpdsMigrateCatalogs(empty, 2);
    CHECK(empty.size() == 3);
    for (const auto& c : fresh) {
        CHECK(c.url.find("https://") == 0);
        CHECK(c.username.empty() && c.password.empty());
    }
    OpdsAppendDefaultCatalogs(fresh);
    CHECK(fresh.size() == 2);
    std::vector<OpdsCatalog> custom = {
        {"Home", "http://192.168.1.10/opds", "user", "test"},
        {"My Gutenberg", "https://gutenberg.org:443/ebooks/search.opds/", {}, {}},
    };
    OpdsAppendDefaultCatalogs(custom);
    CHECK(custom.size() == 3);
    CHECK_EQ(custom[0].url, "http://192.168.1.10/opds");
    CHECK_EQ(custom[0].username, "user");
    CHECK_EQ(custom[0].password, "test");
    CHECK_EQ(custom[1].name, "My Gutenberg");
    std::vector<OpdsCatalog> almost;
    for (int i=0; i<kOpdsMaxCatalogs-1; ++i)
        almost.push_back({"Local", "http://local" + std::to_string(i) + "/opds", {}, {}});
    OpdsAppendDefaultCatalogs(almost);
    CHECK(almost.size() == kOpdsMaxCatalogs);
    CHECK_EQ(almost.back().name, "Project Gutenberg");
    OpdsAppendDefaultCatalogs(almost);
    CHECK(almost.size() == kOpdsMaxCatalogs);
}

int main() {
    TestDefaultCatalogs();
    TestRobustness();
    TestCalibreWeb();
    TestCalibreServer();
    TestGutenberg();
    TestLooseLinks();
    TestErrors();
    TestUrls();
    TestFileNames();
    TestEntities();
    TestAuth();
    TestLimits();
    if (g_failures) {
        std::fprintf(stderr, "%d OPDS check(s) failed\n", g_failures);
        return 1;
    }
    std::puts("PASS OPDS feed parsing, URLs and download names");
    return 0;
}

