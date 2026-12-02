// SPDX-License-Identifier: GPL-3.0-only
// The links on a page: where they are and what they go to. Following them is the app's
// business (and its caution: nothing here is checked).
#include "core/document.hpp"
#include "core/engine.hpp"
#include "core/geometry.hpp"

#include <fpdf_annot.h>
#include <fpdf_doc.h>
#include <fpdf_text.h>
#include <fpdfview.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

namespace pdfz {

namespace detail {
std::string toUtf8(const std::u16string& s);
PageFrame frameOfPage(void* page);
}  // namespace detail

namespace {

constexpr std::size_t kMostLinks = 5000;   // per page
constexpr unsigned long kLongestUri = 8192;  // bytes; longer ones aren't links anyone means

FPDF_DOCUMENT asDoc(void* d) { return static_cast<FPDF_DOCUMENT>(d); }

// PDFium's "get the length, then the bytes" calls, for byte strings ending in a 0.
template <typename Get>
std::string byteText(Get get) {
  const unsigned long bytes = get(nullptr, 0);
  if (bytes <= 1 || bytes > kLongestUri) return {};
  std::string buf(bytes, '\0');
  get(buf.data(), bytes);
  buf.resize(bytes - 1);
  if (const auto end = buf.find('\0'); end != std::string::npos) buf.resize(end);
  return buf;
}

// A destination as read while its link's page is in hand; `top` is worked out afterwards,
// since looking at the page it's on may close this one (the page cache is small).
struct Dest {
  bool hasY = false;
  double y = 0;
};

bool readDest(FPDF_DOCUMENT doc, FPDF_DEST dest, Document::Link& link, Dest& d) {
  if (!dest) return false;
  link.page = FPDFDest_GetDestPageIndex(doc, dest);
  if (link.page < 0) return false;
  FPDF_BOOL hasX = false, hasY = false, hasZoom = false;
  FS_FLOAT x = 0, y = 0, zoom = 0;
  if (FPDFDest_GetLocationInPage(dest, &hasX, &hasY, &hasZoom, &x, &y, &zoom) && hasY) {
    d.hasY = true;
    d.y = y;
  }
  link.kind = Document::Link::Kind::GoTo;
  return true;
}

// What a link annotation does. False for one that does nothing a click can follow.
bool readTarget(FPDF_DOCUMENT doc, FPDF_LINK l, Document::Link& link, Dest& d) {
  if (readDest(doc, FPDFLink_GetDest(doc, l), link, d)) return true;
  FPDF_ACTION action = FPDFLink_GetAction(l);
  if (!action) return false;
  switch (FPDFAction_GetType(action)) {
    case PDFACTION_GOTO:
      return readDest(doc, FPDFAction_GetDest(doc, action), link, d);
    case PDFACTION_URI:
      link.kind = Document::Link::Kind::Uri;
      link.uri = byteText([&](void* buf, unsigned long len) { return FPDFAction_GetURIPath(doc, action, buf, len); });
      return !link.uri.empty();
    case PDFACTION_REMOTEGOTO:
    case PDFACTION_LAUNCH:
      link.kind = Document::Link::Kind::File;
      link.file = byteText([&](void* buf, unsigned long len) { return FPDFAction_GetFilePath(action, buf, len); });
      return true;
    default:
      return false;  // scripts, named commands...
  }
}

bool hiddenLink(FPDF_PAGE page, FPDF_LINK l) {
  FPDF_ANNOTATION a = FPDFLink_GetAnnot(page, l);
  if (!a) return false;
  const int flags = FPDFAnnot_GetFlags(a);
  FPDFPage_CloseAnnot(a);
  return (flags & (FPDF_ANNOT_FLAG_HIDDEN | FPDF_ANNOT_FLAG_NOVIEW)) != 0;
}

bool usable(const RectF& r) { return r.width() > 0.5 && r.height() > 0.5; }

// PDFium gives an address in the text a box per piece of text it's drawn with, which can be
// one per letter (pages printed from a browser), with gaps between: boxes side by side on a
// line become one, a little taller than the letters. Display rects, in reading order.
std::vector<RectF> lineBoxes(const std::vector<RectF>& pieces) {
  std::vector<RectF> out;
  for (const RectF& r : pieces) {
    if (!out.empty()) {
      RectF& box = out.back();
      const double overlap = std::min(box.bottom, r.bottom) - std::max(box.top, r.top);
      const double gap = std::max(r.left - box.right, box.left - r.right);
      if (overlap >= 0.5 * std::min(box.height(), r.height()) && gap <= std::max({box.height(), r.height(), 4.0})) {
        box = {std::min(box.left, r.left), std::min(box.top, r.top), std::max(box.right, r.right), std::max(box.bottom, r.bottom)};
        continue;
      }
    }
    out.push_back(r);
  }
  for (RectF& box : out) box = {box.left - 1, box.top - 1.5, box.right + 1, box.bottom + 1.5};
  return out;
}

}  // namespace

std::vector<Document::Link> Document::links(int index) const {
  std::lock_guard lock(engineMutex());
  std::vector<Link> out;
  if (index < 0 || index >= pageCount()) return out;
  void* cached = cachedPage(index);
  if (!cached) return out;
  const auto page = static_cast<FPDF_PAGE>(cached);
  const PageFrame frame = detail::frameOfPage(cached);
  std::vector<Dest> dests;
  auto add = [&](Link link, const RectF& userRect, const Dest& d) {
    link.rect = frame.toDisplay(userRect);
    if (!usable(link.rect) || out.size() >= kMostLinks) return;
    out.push_back(std::move(link));
    dests.push_back(d);
  };

  // Addresses in the text first: a link annotation over one is what a click there follows.
  if (FPDF_TEXTPAGE text = FPDFText_LoadPage(page)) {
    if (FPDF_PAGELINK web = FPDFLink_LoadWebLinks(text)) {
      const int n = std::min(FPDFLink_CountWebLinks(web), 2000);
      for (int i = 0; i < n; ++i) {
        const int units = FPDFLink_GetURL(web, i, nullptr, 0);  // UTF-16, with the ending 0
        if (units <= 1 || units > int(kLongestUri)) continue;
        std::u16string url(std::size_t(units), u'\0');
        FPDFLink_GetURL(web, i, reinterpret_cast<unsigned short*>(url.data()), units);
        url.resize(std::size_t(units) - 1);
        Link link;
        link.kind = Link::Kind::Uri;
        link.uri = detail::toUtf8(url);
        link.fromText = true;
        if (link.uri.empty()) continue;
        const int rects = std::min(FPDFLink_CountRects(web, i), 512);
        std::vector<RectF> pieces;
        for (int r = 0; r < rects; ++r) {
          double left = 0, top = 0, right = 0, bottom = 0;
          if (FPDFLink_GetRect(web, i, r, &left, &top, &right, &bottom))
            pieces.push_back(frame.toDisplay(
                RectF{std::min(left, right), std::max(top, bottom), std::max(left, right), std::min(top, bottom)}));
        }
        for (const RectF& box : lineBoxes(pieces)) {
          if (out.size() >= kMostLinks) break;
          link.rect = box;
          out.push_back(link);
          dests.push_back({});
        }
      }
      FPDFLink_CloseWebLinks(web);
    }
    FPDFText_ClosePage(text);
  }

  int pos = 0;
  FPDF_LINK l = nullptr;
  int budget = int(kMostLinks);
  while (budget-- > 0 && FPDFLink_Enumerate(page, &pos, &l)) {
    if (!l || hiddenLink(page, l)) continue;
    Link link;
    Dest d;
    if (!readTarget(asDoc(doc_), l, link, d)) continue;
    // A link over several lines of text has a box for each (its QuadPoints).
    const int quads = std::min(FPDFLink_CountQuadPoints(l), 64);
    bool any = false;
    for (int q = 0; q < quads; ++q) {
      FS_QUADPOINTSF p;
      if (!FPDFLink_GetQuadPoints(l, q, &p)) continue;
      const RectF r{std::min({p.x1, p.x2, p.x3, p.x4}), std::max({p.y1, p.y2, p.y3, p.y4}),
                    std::max({p.x1, p.x2, p.x3, p.x4}), std::min({p.y1, p.y2, p.y3, p.y4})};
      if (!usable(frame.toDisplay(r))) continue;
      add(link, r, d);
      any = true;
    }
    FS_RECTF r;
    if (!any && FPDFLink_GetAnnotRect(l, &r))
      add(link, RectF{std::min(r.left, r.right), std::max(r.top, r.bottom), std::max(r.left, r.right), std::min(r.top, r.bottom)}, d);
  }

  // Where on their pages the links inside the document go. (`page` isn't used past here:
  // loading those pages may have closed it.)
  for (std::size_t i = 0; i < out.size(); ++i) {
    Link& link = out[i];
    if (link.kind != Link::Kind::GoTo) continue;
    if (link.page >= pageCount()) link.page = -1;
    if (link.page < 0 || !dests[i].hasY) continue;
    if (void* target = cachedPage(link.page)) {
      const PageFrame f = detail::frameOfPage(target);
      link.top = std::max(0.0, f.toDisplay(PointF{f.x0, dests[i].y}).y);
    }
  }
  std::erase_if(out, [](const Link& link) { return link.kind == Link::Kind::GoTo && link.page < 0; });
  return out;
}

}  // namespace pdfz
