// SPDX-License-Identifier: GPL-3.0-only
#include <doctest.h>

#include "core/document.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using pdfz::Document;
using Link = pdfz::Document::Link;

namespace {

// A PDF of these objects (numbered from 1; 1 is the catalog), as text.
std::vector<std::uint8_t> pdfOf(const std::vector<std::string>& objects) {
  std::string pdf = "%PDF-1.7\n";
  std::vector<std::size_t> offs;
  for (const std::string& body : objects) {
    offs.push_back(pdf.size());
    pdf += std::to_string(offs.size()) + " 0 obj\n" + body + "\nendobj\n";
  }
  const std::size_t xref = pdf.size();
  pdf += "xref\n0 " + std::to_string(offs.size() + 1) + "\n0000000000 65535 f \n";
  for (std::size_t o : offs) {
    char line[24];
    std::snprintf(line, sizeof line, "%010zu 00000 n \n", o);
    pdf += line;
  }
  pdf += "trailer\n<< /Size " + std::to_string(offs.size() + 1) + " /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) +
         "\n%%EOF\n";
  return {pdf.begin(), pdf.end()};
}

std::string stream(const std::string& data) {
  return "<< /Length " + std::to_string(data.size()) + " >>\nstream\n" + data + "\nendstream";
}

bool nearRect(const pdfz::RectF& a, double l, double t, double r, double b, double eps = 0.6) {
  return std::abs(a.left - l) < eps && std::abs(a.top - t) < eps && std::abs(a.right - r) < eps && std::abs(a.bottom - b) < eps;
}

}  // namespace

TEST_CASE("links: web and email addresses, places in the document, other files; not scripts or hidden ones") {
  // Page 1 (300 x 400) has the links; page 2 is where two of them go.
  auto bytes = pdfOf({
      "<< /Type /Catalog /Pages 2 0 R /Dests << /chapter [4 0 R /XYZ 0 300 0] >> >>",
      "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] /Annots [5 0 R 6 0 R 7 0 R 8 0 R 9 0 R 10 0 R 11 0 R 12 0 R] >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] >>",
      "<< /Type /Annot /Subtype /Link /Rect [10 350 110 370] /A << /S /URI /URI (https://example.com/a?b=1) >> >>",
      "<< /Type /Annot /Subtype /Link /Rect [10 300 110 320] /A << /S /URI /URI (mailto:someone@example.com) >> >>",
      "<< /Type /Annot /Subtype /Link /Rect [10 250 110 270] /Dest [4 0 R /XYZ 0 100 0] >>",
      "<< /Type /Annot /Subtype /Link /Rect [10 200 110 220] /A << /S /GoTo /D /chapter >> >>",
      "<< /Type /Annot /Subtype /Link /Rect [10 150 110 170] /A << /S /Launch /F (setup.exe) >> >>",
      "<< /Type /Annot /Subtype /Link /Rect [10 100 110 120] /A << /S /JavaScript /JS (app.alert\\(1\\)) >> >>",
      "<< /Type /Annot /Subtype /Link /Rect [10 50 110 70] /F 2 /A << /S /URI /URI (https://hidden.example) >> >>",
      // Over two lines: a box for each.
      "<< /Type /Annot /Subtype /Link /Rect [150 330 290 370] /QuadPoints [200 370 290 370 200 350 290 350 "
      "150 350 220 350 150 330 220 330] /A << /S /URI /URI (https://example.com/two) >> >>",
  });
  auto [doc, err] = Document::openMemory(bytes);
  REQUIRE(doc);
  const auto links = doc->links(0);
  REQUIRE(links.size() == 7);

  CHECK(links[0].kind == Link::Kind::Uri);
  CHECK(links[0].uri == "https://example.com/a?b=1");
  CHECK(nearRect(links[0].rect, 10, 30, 110, 50));  // display: from the top
  CHECK_FALSE(links[0].fromText);
  CHECK(links[1].uri == "mailto:someone@example.com");

  CHECK(links[2].kind == Link::Kind::GoTo);
  CHECK(links[2].page == 1);
  CHECK(std::abs(links[2].top - 300) < 0.01);
  CHECK(links[3].kind == Link::Kind::GoTo);  // by name
  CHECK(links[3].page == 1);
  CHECK(std::abs(links[3].top - 100) < 0.01);

  CHECK(links[4].kind == Link::Kind::File);
  CHECK(links[4].file == "setup.exe");
  CHECK(links[4].uri.empty());

  CHECK(links[5].uri == "https://example.com/two");
  CHECK(links[6].uri == "https://example.com/two");
  CHECK(nearRect(links[5].rect, 200, 30, 290, 50));
  CHECK(nearRect(links[6].rect, 150, 50, 220, 70));

  CHECK(doc->links(1).empty());
  CHECK(doc->links(2).empty());  // no such page
  CHECK(doc->links(-1).empty());
}

TEST_CASE("links: on a turned page they are where the page shows them") {
  auto bytes = pdfOf({
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] /Rotate 90 /Annots [4 0 R] >>",
      "<< /Type /Annot /Subtype /Link /Rect [10 350 110 370] /A << /S /URI /URI (https://example.com/) >> >>",
  });
  auto [doc, err] = Document::openMemory(bytes);
  REQUIRE(doc);
  const auto links = doc->links(0);
  REQUIRE(links.size() == 1);
  // Shown 400 wide and 300 high; what was near the top left is now near the top right.
  CHECK(nearRect(links[0].rect, 350, 10, 370, 110));
}

TEST_CASE("links: an address written in the text, with a link annotation over another") {
  const std::string text = "BT /F1 12 Tf 20 300 Td (See www.example.org/docs for more.) Tj 0 -40 Td (Or https://example.net/x here.) Tj ET";
  auto bytes = pdfOf({
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> "
      "/Annots [6 0 R] >>",
      stream(text),
      "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
      // Over the second address, going somewhere else: the one a click there follows.
      "<< /Type /Annot /Subtype /Link /Rect [20 255 280 275] /A << /S /URI /URI (https://elsewhere.example/) >> >>",
  });
  auto [doc, err] = Document::openMemory(bytes);
  REQUIRE(doc);
  const auto links = doc->links(0);
  REQUIRE(links.size() == 3);
  CHECK(links[0].fromText);
  CHECK(links[0].uri == "http://www.example.org/docs");
  CHECK(links[0].rect.left > 20);  // after "See "
  CHECK(links[0].rect.top > 85);
  CHECK(links[0].rect.bottom < 105);
  CHECK(links[1].fromText);
  CHECK(links[1].uri == "https://example.net/x");
  CHECK_FALSE(links.back().fromText);  // last: on top
  CHECK(links.back().uri == "https://elsewhere.example/");
}

TEST_CASE("links: an address drawn letter by letter is one box, not one per letter") {
  // As pages printed from a browser have it: every letter its own piece of text.
  std::string text = "BT /F1 12 Tf 20 300 Td ";
  for (char c : std::string("www.example.org/docs")) text += std::string("(") + c + ") Tj ";
  text += "ET";
  auto bytes = pdfOf({
      "<< /Type /Catalog /Pages 2 0 R >>",
      "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
      "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>",
      stream(text),
      "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
  });
  auto [doc, err] = Document::openMemory(bytes);
  REQUIRE(doc);
  const auto links = doc->links(0);
  REQUIRE(links.size() == 1);
  CHECK(links[0].uri == "http://www.example.org/docs");
  CHECK(links[0].rect.left < 22);
  CHECK(links[0].rect.width() > 100);  // the whole address (about 113 points of Helvetica)
  CHECK(links[0].rect.height() < 16);
}
