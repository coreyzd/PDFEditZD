// SPDX-License-Identifier: GPL-3.0-only
#include "DocumentView.hpp"

#include "InlineTextEdit.hpp"
#include "PageRenderer.hpp"
#include "TextSearch.hpp"
#include "ToolIcons.hpp"

#include "core/text.hpp"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDate>
#include <QLocale>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLineF>
#include <QMenu>
#include <QToolTip>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QWheelEvent>

#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {
constexpr double kMargin = 16;  // around the pages, logical pixels
constexpr double kGap = 12;     // between pages
constexpr double kZoomStep = 1.25;

// Highlights are multiplied onto the page, so the text under them stays as dark as it was.
const QColor kSelectionColor(0x9E, 0xC9, 0xFF);
const QColor kMatchColor(0xFF, 0xE4, 0x5C);
const QColor kCurrentMatchColor(0xFF, 0x9F, 0x43);
const QColor kFieldColor(0xDD, 0xE6, 0xFF);

// The comment moved by (dx, dy): everything about where it is.
pdfz::Annotation translated(pdfz::Annotation a, double dx, double dy) {
  a.rect = {a.rect.left + dx, a.rect.top + dy, a.rect.right + dx, a.rect.bottom + dy};
  for (pdfz::RectF& q : a.quads) q = {q.left + dx, q.top + dy, q.right + dx, q.bottom + dy};
  for (auto& stroke : a.ink)
    for (pdfz::PointF& p : stroke) p = {p.x + dx, p.y + dy};
  for (pdfz::PointF& p : a.callout) p = {p.x + dx, p.y + dy};
  return a;
}

// `to`, brought back along the line from `from` (on the page) until it's on the page too, so
// the line keeps its direction (a 45-degree one stays 45 degrees at the page's edge).
pdfz::PointF alongOntoPage(pdfz::PointF from, pdfz::PointF to, pdfz::SizeF page) {
  double t = 1;
  const double dx = to.x - from.x, dy = to.y - from.y;
  if (to.x < 0 && dx < 0) t = std::min(t, -from.x / dx);
  if (to.x > page.width && dx > 0) t = std::min(t, (page.width - from.x) / dx);
  if (to.y < 0 && dy < 0) t = std::min(t, -from.y / dy);
  if (to.y > page.height && dy > 0) t = std::min(t, (page.height - from.y) / dy);
  t = std::max(0.0, t);
  return {from.x + dx * t, from.y + dy * t};
}

// What a selected comment's frame goes round.
pdfz::RectF boundsOf(const pdfz::Annotation& a) {
  if (pdfz::isTextMarkup(a.kind) && !a.quads.empty()) {
    pdfz::RectF r;
    for (const pdfz::RectF& q : a.quads) r = r.united(q);
    return r;
  }
  return a.isCallout() ? calloutBounds(a) : a.rect;
}

// A new callout, from the press on what it points to (`tip`) to where the mouse is (`end`); a
// click alone puts its box up and to the right.
pdfz::Annotation newCallout(const MarkupStyle& style, pdfz::PointF tip, pdfz::PointF end, bool moved, pdfz::SizeF page) {
  pdfz::Annotation a;
  a.kind = pdfz::AnnotKind::FreeText;
  applyStyle(a, style);
  a.subject = "Callout";
  const double line = QFontMetricsF(fontFor(a.fontName, 1000)).height() / 1000 * a.fontSize;
  if (!moved) end = {tip.x + 40, tip.y - 40};
  placeCallout(a, tip, end, 144, line + 2 * textBoxPadding(a), page.width, page.height);
  return a;
}
}  // namespace

DocumentView::DocumentView(PageRenderer* renderer, TextCache* text, TextSearch* search, AnnotationCache* annots,
                           FieldCache* fields, LinkCache* links, ContentCache* content, QWidget* parent)
    : QAbstractScrollArea(parent), renderer_(renderer), text_(text), search_(search), annots_(annots), fields_(fields),
      links_(links), content_(content) {
  // Always shown, so fitting the width never makes it appear and change the width again.
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  setFrameShape(QFrame::NoFrame);
  setFocusPolicy(Qt::StrongFocus);
  viewport()->setCursor(Qt::OpenHandCursor);
  viewport()->setMouseTracking(true);  // the cursor turns into a text cursor over text
  viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
  verticalScrollBar()->setSingleStep(40);
  horizontalScrollBar()->setSingleStep(40);

  requestTimer_.setSingleShot(true);
  requestTimer_.setInterval(0);
  connect(&requestTimer_, &QTimer::timeout, this, &DocumentView::sendRequests);
  autoScroll_.setInterval(30);
  connect(&autoScroll_, &QTimer::timeout, this, &DocumentView::autoScrollStep);
  connect(renderer_, &PageRenderer::tileReady, this, &DocumentView::onTileReady);
  connect(renderer_, &PageRenderer::previewReady, this, &DocumentView::onPreviewReady);
}

double DocumentView::pixelsPerPoint() const { return zoom_ * logicalDpiX() / 72.0; }

double DocumentView::fitZoom(FitMode mode) const {
  const auto& doc = renderer_->document();
  if (!doc || doc->pageCount() == 0) return zoom_;
  const double dpiScale = logicalDpiX() / 72.0;
  const double availW = std::max(40.0, viewport()->width() - 2 * kMargin);
  const double availH = std::max(40.0, viewport()->height() - 2 * kMargin);
  if (mode == FitMode::Width) {
    double maxW = 0;
    for (int i = 0; i < doc->pageCount(); ++i) maxW = std::max(maxW, doc->pageSize(i).width);
    return maxW > 0 ? availW / (maxW * dpiScale) : zoom_;
  }
  if (mode == FitMode::Page) {
    const pdfz::SizeF s = doc->pageSize(std::clamp(currentPage_, 0, doc->pageCount() - 1));
    if (s.width <= 0 || s.height <= 0) return zoom_;
    return std::min(availW / (s.width * dpiScale), availH / (s.height * dpiScale));
  }
  return zoom_;
}

void DocumentView::relayout() {
  layoutDpi_ = logicalDpiX();
  if (fitMode_ != FitMode::None) zoom_ = std::clamp(fitZoom(fitMode_), kMinZoom, kMaxZoom);

  pageRects_.clear();
  const auto& doc = renderer_->document();
  if (!doc || doc->pageCount() == 0) {
    contentSize_ = {};
    updateScrollBars();
    return;
  }
  const double ppp = pixelsPerPoint();
  double maxW = 0;
  for (int i = 0; i < doc->pageCount(); ++i) maxW = std::max(maxW, doc->pageSize(i).width * ppp);
  const double contentW = maxW + 2 * kMargin;
  const double layoutW = std::max(contentW, double(viewport()->width()));
  double y = kMargin;
  pageRects_.reserve(std::size_t(doc->pageCount()));
  for (int i = 0; i < doc->pageCount(); ++i) {
    const pdfz::SizeF s = doc->pageSize(i);
    const double w = s.width * ppp;
    const double h = s.height * ppp;
    // Whole logical pixels, so page edges are crisp.
    pageRects_.emplace_back(std::round((layoutW - w) / 2), std::round(y), std::round(w), std::round(h));
    y += std::round(h) + kGap;
  }
  contentSize_ = {contentW, y - kGap + kMargin};
  updateScrollBars();
  layoutEditor(true);
  layoutFieldEditor(true);
  layoutContentEditor(true);
}

void DocumentView::updateScrollBars() {
  const QSize vp = viewport()->size();
  horizontalScrollBar()->setRange(0, std::max(0, int(std::ceil(contentSize_.width())) - vp.width()));
  horizontalScrollBar()->setPageStep(vp.width());
  verticalScrollBar()->setRange(0, std::max(0, int(std::ceil(contentSize_.height())) - vp.height()));
  verticalScrollBar()->setPageStep(std::max(1, vp.height() - 40));
}

void DocumentView::documentChanged(bool keepPosition) {
  const int keepPage = currentPage_;
  pressedLinkPage_ = -1;
  double keepOffset = 0;  // how far into the current page the view's top was
  if (keepPosition && keepPage < int(pageRects_.size()))
    keepOffset = (verticalScrollBar()->value() - pageRects_[keepPage].top()) / pageRects_[keepPage].height();

  relayout();
  const int n = int(pageRects_.size());
  if (keepPosition && n > 0) {
    const int p = std::clamp(keepPage, 0, n - 1);
    verticalScrollBar()->setValue(int(std::lround(pageRects_[p].top() + keepOffset * pageRects_[p].height())));
  } else {
    verticalScrollBar()->setValue(0);
    horizontalScrollBar()->setValue(0);
  }
  currentPage_ = -1;
  updateCurrentPage();
  emit zoomChanged(zoom_, fitMode_);
  viewport()->update();
}

void DocumentView::goToPage(int page) {
  if (pageRects_.empty()) return;
  page = std::clamp(page, 0, int(pageRects_.size()) - 1);
  verticalScrollBar()->setValue(int(pageRects_[page].top() - kMargin));
  // Asked for by number: that's the current page, even if it's the last one and can't scroll
  // all the way up.
  if (currentPage_ != page) {
    currentPage_ = page;
    emit currentPageChanged(page);
  }
}

void DocumentView::goToPoint(int page, double top) {
  if (page < 0 || page >= int(pageRects_.size())) return;
  if (top < 0) {
    goToPage(page);
    return;
  }
  const double ppp = pagePixelsPerPoint(page);
  verticalScrollBar()->setValue(int(std::lround(pageRects_[std::size_t(page)].top() + top * ppp - kMargin)));
  updateCurrentPage();
}

bool DocumentView::isPageVisible(int page) const {
  if (page < 0 || page >= int(pageRects_.size())) return false;
  return visibleRect().intersects(pageRects_[std::size_t(page)]);
}

void DocumentView::setZoom(double zoom) {
  applyZoom(zoom, FitMode::None, viewport()->rect().center());
}

void DocumentView::setFitMode(FitMode mode) {
  if (mode == FitMode::None) {
    fitMode_ = mode;
    emit zoomChanged(zoom_, fitMode_);
    return;
  }
  const int page = currentPage_;
  applyZoom(fitZoom(mode), mode, viewport()->rect().center());
  if (mode == FitMode::Page) goToPage(page);
}

void DocumentView::zoomIn() { setZoom(zoom_ * kZoomStep); }
void DocumentView::zoomOut() { setZoom(zoom_ / kZoomStep); }

void DocumentView::applyZoom(double zoom, FitMode mode, QPoint anchor) {
  zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
  const QPointF scroll(horizontalScrollBar()->value(), verticalScrollBar()->value());
  const QPointF content = scroll + QPointF(anchor);
  int page = -1;
  QPointF rel;
  if (!pageRects_.empty()) {
    page = pageAt(content.y());
    const QRectF& r = pageRects_[page];
    rel = {(content.x() - r.left()) / r.width(), (content.y() - r.top()) / r.height()};
  }

  zoom_ = zoom;
  fitMode_ = mode;
  relayout();  // in a fit mode this recomputes the same zoom

  if (page >= 0 && page < int(pageRects_.size())) {
    const QRectF& r = pageRects_[page];
    const QPointF now(r.left() + rel.x() * r.width(), r.top() + rel.y() * r.height());
    horizontalScrollBar()->setValue(int(std::lround(now.x() - anchor.x())));
    verticalScrollBar()->setValue(int(std::lround(now.y() - anchor.y())));
  }
  updateCurrentPage();
  emit zoomChanged(zoom_, fitMode_);
  viewport()->update();
}

QRectF DocumentView::visibleRect() const {
  return QRectF(horizontalScrollBar()->value(), verticalScrollBar()->value(), viewport()->width(),
                viewport()->height());
}

int DocumentView::pageAt(double contentY) const {
  if (pageRects_.empty()) return -1;
  // The last page starting at or above y (the gap below a page counts as that page).
  auto it = std::upper_bound(pageRects_.begin(), pageRects_.end(), contentY,
                             [](double y, const QRectF& r) { return y < r.top(); });
  return std::max(0, int(it - pageRects_.begin()) - 1);
}

void DocumentView::updateCurrentPage() {
  if (pageRects_.empty()) return;
  const QRectF vis = visibleRect();
  const int first = pageAt(vis.top());
  const int last = pageAt(vis.bottom());
  int best = first;
  double bestH = -1;
  for (int i = first; i <= last; ++i) {
    const double h = pageRects_[i].intersected(vis).height();
    if (h > bestH + 0.5) {  // ties go to the page higher up
      best = i;
      bestH = h;
    }
  }
  if (best != currentPage_) {
    currentPage_ = best;
    emit currentPageChanged(best);
  }
}

void DocumentView::resizeEvent(QResizeEvent* e) {
  QAbstractScrollArea::resizeEvent(e);
  if (fitMode_ != FitMode::None) {
    // Keep the same spot of the same page at the top while the zoom follows the window.
    applyZoom(fitZoom(fitMode_), fitMode_, QPoint(0, 0));
  } else {
    documentChanged(true);
  }
}

void DocumentView::scrollContentsBy(int, int) {
  layoutEditor(false);
  layoutFieldEditor(false);
  layoutContentEditor(false);
  updateCurrentPage();
  viewport()->update();
}

void DocumentView::paintEvent(QPaintEvent*) {
  if (layoutDpi_ != logicalDpiX()) documentChanged(true);  // moved to a screen with another DPI

  QPainter p(viewport());
  p.fillRect(viewport()->rect(), palette().color(QPalette::Window).darker(125));
  if (pageRects_.empty()) return;

  const auto& doc = renderer_->document();
  const QRectF vis = visibleRect();
  const QPointF scroll = vis.topLeft();
  const double ppp = pixelsPerPoint();
  const double dpr = devicePixelRatioF();
  const int scaleKey = PageRenderer::scaleKeyFor(ppp * dpr);
  const double scale = scaleKey / 1000.0;
  const double devPerLogical = scale / ppp;  // ~dpr
  const int T = PageRenderer::kTileSize;

  p.setRenderHint(QPainter::SmoothPixmapTransform);
  const int first = pageAt(vis.top());
  const int last = pageAt(vis.bottom());
  for (int i = first; i <= last; ++i) {
    const QRectF r = pageRects_[i].translated(-scroll);
    if (!r.intersects(QRectF(viewport()->rect()))) continue;
    p.fillRect(r.translated(2, 2), QColor(0, 0, 0, 50));  // shadow
    p.fillRect(r, Qt::white);

    const QImage preview = renderer_->preview(i);
    if (!preview.isNull()) p.drawImage(r, preview);

    const pdfz::SizeF s = doc->pageSize(i);
    const int pageDevW = int(std::ceil(s.width * scale));
    const int pageDevH = int(std::ceil(s.height * scale));
    // At this size the preview is as sharp as tiles would be.
    if (!preview.isNull() && pageDevW <= preview.width() && pageDevH <= preview.height()) continue;

    const QRectF part = r.intersected(QRectF(viewport()->rect()));

    // What was rendered at other zooms, scaled to this one, until this zoom's tiles arrive: a
    // zoom or a resize shows the page a little soft for a moment instead of blank or blurry.
    // Sharpest last, so it ends up on top; the current zoom's tiles cover them all.
    auto others = renderer_->otherTiles(i, scaleKey);
    if (!others.empty()) {
      const double previewScale = preview.isNull() ? 0 : preview.width() / s.width;
      std::sort(others.begin(), others.end(),
                [](const auto& a, const auto& b) { return a.first.scaleKey < b.first.scaleKey; });
      const double pagePpp = r.width() / s.width;  // logical pixels per point on this page
      for (const auto& [key, img] : others) {
        const double os = key.scale();
        if (os <= previewScale) continue;  // no better than the preview
        const QRectF target(r.left() + key.tx * T / os * pagePpp, r.top() + key.ty * T / os * pagePpp,
                            img.width() / os * pagePpp, img.height() / os * pagePpp);
        if (target.intersects(part)) p.drawImage(target, img);
      }
    }

    const int tx0 = std::max(0, int((part.left() - r.left()) * devPerLogical) / T);
    const int ty0 = std::max(0, int((part.top() - r.top()) * devPerLogical) / T);
    const int tx1 = std::min((pageDevW - 1) / T, int((part.right() - r.left()) * devPerLogical) / T);
    const int ty1 = std::min((pageDevH - 1) / T, int((part.bottom() - r.top()) * devPerLogical) / T);
    for (int ty = ty0; ty <= ty1; ++ty) {
      for (int tx = tx0; tx <= tx1; ++tx) {
        const QImage img = renderer_->tile({i, scaleKey, tx, ty});
        if (img.isNull()) continue;
        const QRectF target(r.left() + tx * T / devPerLogical, r.top() + ty * T / devPerLogical,
                            img.width() / devPerLogical, img.height() / devPerLogical);
        p.drawImage(target, img);
      }
    }
  }

  // Form fields that can be filled in, tinted (multiplied, so what's in them stays readable).
  p.setCompositionMode(QPainter::CompositionMode_Multiply);
  p.setPen(Qt::NoPen);
  if (highlightFields_ && fields_->hasForm())
    for (int i = first; i <= last; ++i)
      for (const pdfz::FormField& f : *fields_->get(i))
        if (isFillable(f) && !f.readOnly) p.fillRect(toViewport(i, f.rect), kFieldColor);

  // Search matches, then the selection, over the pages.
  for (int i = first; i <= last; ++i) {
    const auto [m0, m1] = search_->matchesOnPage(i);
    const auto [s0, s1] = selectionOn(i);
    if (m0 == m1 && s0 == s1) continue;
    const auto text = text_->get(i);
    if (!text || text->empty()) continue;
    for (int m = m0; m < m1; ++m) {
      const SearchMatch& match = search_->matches()[std::size_t(m)];
      const QColor c = m == search_->current() ? kCurrentMatchColor : kMatchColor;
      for (const pdfz::RectF& r : text->selectionRects(match.start, match.end)) p.fillRect(toViewport(i, r), c);
    }
    // Going to a match selects it (so Ctrl+C copies it); it's shown in the match color alone.
    bool selectionIsCurrentMatch = false;
    if (search_->current() >= m0 && search_->current() < m1) {
      const SearchMatch& cur = search_->matches()[std::size_t(search_->current())];
      selectionIsCurrentMatch = cur.start == s0 && cur.end == s1;
    }
    if (s0 != s1 && !selectionIsCurrentMatch)
      for (const pdfz::RectF& r : text->selectionRects(s0, s1)) p.fillRect(toViewport(i, r), kSelectionColor);
  }
  paintOverlays(p);
  scheduleRequests();
}

void DocumentView::scheduleRequests() {
  if (!requestTimer_.isActive()) requestTimer_.start();
}

// Asks for what's on screen first, then what's just above and below it.
void DocumentView::sendRequests() {
  const auto& doc = renderer_->document();
  if (!doc || pageRects_.empty()) {
    renderer_->requestView({}, {});
    return;
  }
  const double ppp = pixelsPerPoint();
  const int scaleKey = PageRenderer::scaleKeyFor(ppp * devicePixelRatioF());
  const double scale = scaleKey / 1000.0;
  const double devPerLogical = scale / ppp;
  const int T = PageRenderer::kTileSize;
  const QRectF vis = visibleRect();

  std::vector<int> previews;
  std::vector<TileKey> tiles;
  // What's on screen comes first; what's just off it only while the cache has room for all of
  // it (a huge screen at a high zoom).
  int wanted = 0;
  const int maxWanted = PageRenderer::kTileBudget * 3 / 4;
  auto addRegion = [&](const QRectF& region, bool withPreviews) {
    const int first = pageAt(region.top());
    const int last = pageAt(region.bottom());
    for (int i = first; i <= last; ++i) {
      const QRectF& r = pageRects_[i];
      const QRectF part = r.intersected(region);
      if (part.isEmpty()) continue;
      bool previewFresh = false;
      renderer_->preview(i, &previewFresh);
      if (withPreviews && !previewFresh && std::find(previews.begin(), previews.end(), i) == previews.end())
        previews.push_back(i);
      const pdfz::SizeF s = doc->pageSize(i);
      const int pageDevW = int(std::ceil(s.width * scale));
      const int pageDevH = int(std::ceil(s.height * scale));
      if (pageDevW <= PageRenderer::kPreviewBox && pageDevH <= PageRenderer::kPreviewBox) continue;
      const int tx0 = std::max(0, int((part.left() - r.left()) * devPerLogical) / T);
      const int ty0 = std::max(0, int((part.top() - r.top()) * devPerLogical) / T);
      const int tx1 = std::min((pageDevW - 1) / T, int((part.right() - r.left()) * devPerLogical) / T);
      const int ty1 = std::min((pageDevH - 1) / T, int((part.bottom() - r.top()) * devPerLogical) / T);
      for (int ty = ty0; ty <= ty1; ++ty)
        for (int tx = tx0; tx <= tx1; ++tx) {
          if (++wanted > maxWanted && region != vis) return;
          const TileKey key{i, scaleKey, tx, ty};
          bool fresh = false;
          renderer_->tile(key, &fresh);
          if (!fresh && std::find(tiles.begin(), tiles.end(), key) == tiles.end()) tiles.push_back(key);
        }
    }
  };
  addRegion(vis, true);
  addRegion(vis.translated(0, vis.height()), true);              // the next screenful
  addRegion(vis.translated(0, -vis.height() / 2).intersected(QRectF(0, 0, contentSize_.width(), vis.top())), false);
  renderer_->requestView(previews, tiles);
}

void DocumentView::onTileReady(const TileKey& key) {
  if (key.scaleKey != PageRenderer::scaleKeyFor(pixelsPerPoint() * devicePixelRatioF())) return;
  if (key.page < 0 || key.page >= int(pageRects_.size())) return;
  if (pageRects_[key.page].intersects(visibleRect())) viewport()->update();
}

void DocumentView::onPreviewReady(int page) {
  if (page < 0 || page >= int(pageRects_.size())) return;
  if (pageRects_[page].intersects(visibleRect())) viewport()->update();
}

void DocumentView::wheelEvent(QWheelEvent* e) {
  if (e->modifiers() & Qt::ControlModifier) {
    const double steps = e->angleDelta().y() / 120.0;
    if (steps != 0) applyZoom(zoom_ * std::pow(1.1, steps), FitMode::None, e->position().toPoint());
    e->accept();
    return;
  }
  QAbstractScrollArea::wheelEvent(e);
}

void DocumentView::keyReleaseEvent(QKeyEvent* e) {
  if (e->key() == Qt::Key_Shift && drag_ != Drag::None) {
    snapShift_ = false;
    viewport()->update();
  }
  QAbstractScrollArea::keyReleaseEvent(e);
}

void DocumentView::keyPressEvent(QKeyEvent* e) {
  if (e->key() == Qt::Key_Shift && drag_ != Drag::None) {  // lines snap to 45 degrees from now
    snapShift_ = true;
    viewport()->update();
  }
  const bool noHScroll = horizontalScrollBar()->maximum() == 0;
  // The arrow keys move what's selected a point (Shift: ten): Edit PDF's selection, or the
  // selected comment (a stamp, a signature, a text box, something placed with Fill & Sign).
  if (!(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
    const double step = (e->modifiers() & Qt::ShiftModifier) ? 10 : 1;
    double dx = 0, dy = 0;
    switch (e->key()) {
      case Qt::Key_Left: dx = -step; break;
      case Qt::Key_Right: dx = step; break;
      case Qt::Key_Up: dy = -step; break;
      case Qt::Key_Down: dy = step; break;
      default: break;
    }
    if (dx != 0 || dy != 0) {
      if (tool_ == Tool::Edit && contentPage_ >= 0) {
        transformContentSelection(pdfz::Affine::translate(dx, dy), tr("Move"));
        e->accept();
        return;
      }
      if (nudgeSelectedAnnotation(dx, dy)) {
        e->accept();
        return;
      }
    }
  }
  switch (e->key()) {
    case Qt::Key_Escape:
      // Each press undoes one thing: the drag in progress, then the selection, then the tool.
      if (drag_ != Drag::None) {
        drag_ = Drag::None;
        inkPoints_.clear();
        viewport()->update();
        return;
      }
      if (selPage_ >= 0 || hasSelection() || focusPage_ >= 0 || contentPage_ >= 0) {
        clearAnnotationSelection();
        clearSelection();
        setFieldFocus(-1, -1);
        clearContentSelection();
        return;
      }
      if (tool_ != Tool::Select) emit toolResetRequested();
      else emit escapePressedAtRest();
      return;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
      if (selPage_ >= 0) {
        emit annotationDeleteRequested(selPage_, selIndex_);
        return;
      }
      if (contentPage_ >= 0) {
        const int page = contentPage_;
        const std::vector<int> objs = contentSelectionObjects();
        clearContentSelection();
        emit contentDeleteRequested(page, objs);
        return;
      }
      break;
    case Qt::Key_Space:
    case Qt::Key_Return:
    case Qt::Key_Enter:
      if (const pdfz::FormField* f = focusedField()) {
        const pdfz::FormField copy = *f;
        activateField(focusPage_, copy);
        return;
      }
      if (e->key() != Qt::Key_Space) break;
      verticalScrollBar()->triggerAction(e->modifiers() & Qt::ShiftModifier ? QScrollBar::SliderPageStepSub
                                                                            : QScrollBar::SliderPageStepAdd);
      return;
    case Qt::Key_Home: goToPage(0); return;
    case Qt::Key_End: goToPage(int(pageRects_.size()) - 1); return;
    case Qt::Key_Left:
      if (noHScroll) { goToPage(currentPage_ - 1); return; }
      break;
    case Qt::Key_Right:
      if (noHScroll) { goToPage(currentPage_ + 1); return; }
      break;
    default: break;
  }
  QAbstractScrollArea::keyPressEvent(e);
}

namespace {
bool isTextMarkupTool(MarkupTool t) {
  return t == MarkupTool::Highlight || t == MarkupTool::Underline || t == MarkupTool::StrikeOut;
}
bool isDragTool(MarkupTool t) {
  return t == MarkupTool::TextBox || t == MarkupTool::Callout || t == MarkupTool::FillText || t == MarkupTool::Pen ||
         t == MarkupTool::Rectangle ||
         t == MarkupTool::Ellipse || t == MarkupTool::Line || t == MarkupTool::Arrow;
}
}  // namespace

// Left button, depending on the tool: pick a comment, select text, draw a markup, or move the
// pages. The middle button always moves the pages.
void DocumentView::mousePressEvent(QMouseEvent* e) {
  const QPointF pos = e->position();
  const bool left = e->button() == Qt::LeftButton;
  pressedLinkPage_ = -1;
  // A side of the box being typed in (Edit PDF): it's made wider or narrower, the text wrapping
  // again in it, and the typing goes on.
  if (left && contentEditor_) {
    const int side = editorHandleUnder(pos);
    if (side >= 0) {
      drag_ = Drag::WidenEditor;
      dragPage_ = editing_.page;
      resizeCorner_ = side;
      dragStart_ = dragNow_ = pointOnPage(dragPage_, pos);
      dragMoved_ = false;
      const double ppp = pagePixelsPerPoint(dragPage_);
      widenFromX_ = editing_.origin.x;
      widenFromWidth_ = editing_.width > 0 ? editing_.width : contentEditor_->textWidth() / ppp / editorTextScale();
      e->accept();
      return;
    }
  }
  commitTextEdit();  // a click outside the box being typed in ends the typing
  commitFieldEdit();
  commitContentEdit();
  setFocus();
  if (tool_ == Tool::Edit && e->button() == Qt::LeftButton) {
    editPress(e);
    return;
  }

  // The selected comment's handles (a line's ends, a callout's tip and knee, the corners and
  // sides), then the comment itself.
  snapShift_ = (e->modifiers() & Qt::ShiftModifier) != 0;
  moveCalloutBox_ = false;
  if (left && tool_ != Tool::Hand) {
    const int handle = pointHandleUnder(pos);
    if (handle >= 0) {
      drag_ = Drag::MoveHandle;
      dragPage_ = selPage_;
      resizeCorner_ = handle;
      dragStart_ = dragNow_ = pointOnPage(selPage_, pos);
      dragMoved_ = false;
      e->accept();
      return;
    }
    const int corner = resizeHandleUnder(pos);
    if (corner >= 0) {
      drag_ = Drag::ResizeAnnot;
      dragPage_ = selPage_;
      resizeCorner_ = corner;
      dragStart_ = dragNow_ = pointOnPage(selPage_, pos);
      dragMoved_ = false;
      e->accept();
      return;
    }
  }
  if (left && tool_ == Tool::Select) {
    int page, pos2;
    if (annotationUnder(pos, page, pos2)) {
      const auto list = annots_->get(page);
      const pdfz::Annotation& a = (*list)[std::size_t(pos2)];
      selectAnnotation(page, a.index, false);
      clearSelection();
      if (canMove(a)) {
        drag_ = Drag::MoveAnnot;
        dragPage_ = page;
        dragStart_ = dragNow_ = pointOnPage(page, pos);
        dragMoved_ = false;
        // A callout dragged by its box: the box (and the knee) move, what it points to doesn't.
        // By its leader: all of it.
        const double tol = 3 / pagePixelsPerPoint(page);
        const pdfz::RectF b = a.rect.normalized();
        moveCalloutBox_ = a.isCallout() && dragStart_.x() >= b.left - tol && dragStart_.x() <= b.right + tol &&
                          dragStart_.y() >= b.top - tol && dragStart_.y() <= b.bottom + tol;
      }
      e->accept();
      return;
    }
    clearAnnotationSelection();
    int fieldPage, fieldPos;
    if (fieldUnder(pos, fieldPage, fieldPos)) {
      clearSelection();
      const pdfz::FormField f = (*fields_->get(fieldPage))[std::size_t(fieldPos)];
      activateField(fieldPage, f);
      e->accept();
      return;
    }
    setFieldFocus(-1, -1);
  }

  // On a link: let go where it went down, the button follows it (mouseReleaseEvent). The
  // press does what it would anyway, so text under a link can still be selected by dragging
  // and the pages moved by one.
  if (left && !(e->modifiers() & Qt::ShiftModifier) && linkUnder(pos, pressedLinkPage_, pressedLink_))
    linkPressPos_ = pos.toPoint();
  else
    pressedLinkPage_ = -1;

  const bool selectsText = tool_ == Tool::Select || (tool_ == Tool::Markup && isTextMarkupTool(markupTool_));
  if (left && selectsText) {
    // The third click of a triple click selects the whole line.
    if (tool_ == Tool::Select && sinceDoubleClick_.isValid() &&
        sinceDoubleClick_.elapsed() < QApplication::doubleClickInterval() &&
        (e->position().toPoint() - doubleClickPos_).manhattanLength() < 6) {
      sinceDoubleClick_.invalidate();
      int page;
      QPointF pt;
      if (pagePointAt(pos, page, pt, false))
        if (const auto text = text_->get(page)) {
          const int c = text->charAt(pt.x(), pt.y(), 2);
          if (c >= 0) {
            const auto [ls, le] = text->lineAt(c);
            setSelection({page, ls}, {page, le});
          }
        }
      e->accept();
      return;
    }
    if (overText(pos) || ((e->modifiers() & Qt::ShiftModifier) && hasSelection())) {
      int page;
      QPointF pt;
      pagePointAt(pos, page, pt, true);
      const auto text = text_->get(page);
      const int caret = text ? std::max(0, text->caretAt(pt.x(), pt.y())) : 0;
      if (e->modifiers() & Qt::ShiftModifier) setSelection(anchor_, {page, caret});  // extend
      else setSelection({page, caret}, {page, caret});
      selecting_ = true;
      lastMousePos_ = pos.toPoint();
      e->accept();
      return;
    }
    clearSelection();
  }

  if (left && tool_ == Tool::Place) {
    int page;
    QPointF pt;
    if (pagePointAt(pos, page, pt, false)) {
      const pdfz::SizeF s = renderer_->document()->pageSize(page);
      const double w = std::min(placeSize_.width(), s.width), h = std::min(placeSize_.height(), s.height);
      const double x = std::clamp(pt.x() - w / 2, 0.0, s.width - w), y = std::clamp(pt.y() - h / 2, 0.0, s.height - h);
      pdfz::Annotation a = placeStamp_;
      a.rect = {x, y, x + w, y + h};
      const bool again = placesMany();
      if (!again) hoverPage_ = -1;
      emit stampCreated(page, a, placeDrawing_);
      if (!again) emit toolResetRequested();  // a stamp: one at a time
    }
    e->accept();
    return;
  }

  if (left && tool_ == Tool::Markup && !isTextMarkupTool(markupTool_)) {
    int page;
    QPointF pt;
    if (pagePointAt(pos, page, pt, false)) {
      clearSelection();
      clearAnnotationSelection();
      if (markupTool_ == MarkupTool::Note) {
        pdfz::Annotation a;
        a.kind = pdfz::AnnotKind::Note;
        const pdfz::SizeF s = renderer_->document()->pageSize(page);
        const double x = std::clamp(pt.x(), 0.0, std::max(0.0, s.width - 20));
        const double y = std::clamp(pt.y(), 0.0, std::max(0.0, s.height - 20));
        a.rect = {x, y, x + 20, y + 20};
        applyStyle(a, markupStyle_);
        emit annotationCreated(page, a);
      } else if (markupTool_ == MarkupTool::FillText && [&] {
                   int ap, al;
                   if (!annotationUnder(pos, ap, al)) return false;
                   const pdfz::Annotation& hit = (*annots_->get(ap))[std::size_t(al)];
                   if (hit.kind != pdfz::AnnotKind::FreeText) return false;
                   emit annotationEditRequested(ap, hit.index);  // type in it again
                   return true;
                 }()) {
        // done
      } else if (markSubject(markupTool_)) {
        placeMark(page, pt);
      } else if (markupTool_ == MarkupTool::Date) {
        placeDate(page, pt);
      } else if (isDragTool(markupTool_)) {
        drag_ = Drag::Create;
        dragPage_ = page;
        dragStart_ = dragNow_ = pt;
        dragMoved_ = false;
        inkPoints_.assign(1, pdfz::PointF{pt.x(), pt.y()});
      }
      e->accept();
      return;
    }
  }

  if (left || e->button() == Qt::MiddleButton) {
    panning_ = true;
    panLast_ = pos.toPoint();
    viewport()->setCursor(Qt::ClosedHandCursor);
    e->accept();
    return;
  }
  QAbstractScrollArea::mousePressEvent(e);
}

void DocumentView::mouseDoubleClickEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton && tool_ == Tool::Edit) {
    int page, pos;
    if (contentUnder(e->position(), page, pos)) {
      const pdfz::ContentBlock b = (*content_->get(page))[std::size_t(pos)];
      drag_ = Drag::None;
      if (b.kind == pdfz::ContentBlock::Kind::Text && b.editable) emit contentEditRequested(page, b);
    }
    e->accept();
    return;
  }
  if (e->button() != Qt::LeftButton || tool_ != Tool::Select) return QAbstractScrollArea::mouseDoubleClickEvent(e);
  int page, listPos;
  if (annotationUnder(e->position(), page, listPos)) {
    drag_ = Drag::None;
    emit annotationEditRequested(page, (*annots_->get(page))[std::size_t(listPos)].index);
    e->accept();
    return;
  }
  QPointF pt;
  if (pagePointAt(e->position(), page, pt, false)) {
    if (const auto text = text_->get(page)) {
      const int c = text->charAt(pt.x(), pt.y(), 2);
      if (c >= 0) {
        const auto [ws, we] = text->wordAt(c);
        setSelection({page, ws}, {page, we});
        selecting_ = false;
        sinceDoubleClick_.start();
        doubleClickPos_ = e->position().toPoint();
      }
    }
  }
  e->accept();
}

void DocumentView::mouseMoveEvent(QMouseEvent* e) {
  if (drag_ != Drag::None) {
    snapShift_ = (e->modifiers() & Qt::ShiftModifier) != 0;
    QPointF pt = pointOnPage(dragPage_, e->position());
    if (renderer_->document()) {  // keep drawing on the page
      const pdfz::SizeF s = renderer_->document()->pageSize(dragPage_);
      pt = {std::clamp(pt.x(), 0.0, s.width), std::clamp(pt.y(), 0.0, s.height)};
    }
    const double movedPx = QLineF(dragStart_, pt).length() * pagePixelsPerPoint(dragPage_);
    if (movedPx > 3) dragMoved_ = true;
    if (drag_ == Drag::Create && markupTool_ == MarkupTool::Pen) {
      const pdfz::PointF& last = inkPoints_.back();
      if (std::hypot(pt.x() - last.x, pt.y() - last.y) * pagePixelsPerPoint(dragPage_) >= 1.5)
        inkPoints_.push_back({pt.x(), pt.y()});
    }
    dragNow_ = pt;
    if (drag_ == Drag::WidenEditor && contentEditor_) {
      const double dx = pt.x() - dragStart_.x(), least = std::max(editing_.style.size, 6.0);
      if (resizeCorner_ == 1) {
        editing_.width = std::max(least, widenFromWidth_ + dx);
      } else {
        const double w = std::max(least, widenFromWidth_ - dx);
        editing_.origin.x = widenFromX_ + widenFromWidth_ - w;
        editing_.width = w;
      }
      contentEditor_->setAutoWidth(false);
      fitContentEditor();
    }
    viewport()->update();
    e->accept();
    return;
  }
  if (selecting_) {
    lastMousePos_ = e->position().toPoint();
    extendSelectionTo(e->position());
    // Past the top or bottom edge: keep scrolling (and selecting) while the mouse is there.
    const bool outside = lastMousePos_.y() < 0 || lastMousePos_.y() > viewport()->height();
    if (outside && !autoScroll_.isActive()) autoScroll_.start();
    if (!outside) autoScroll_.stop();
    e->accept();
    return;
  }
  if (panning_) {
    const QPoint pos = e->position().toPoint();
    const QPoint d = pos - panLast_;
    panLast_ = pos;
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - d.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() - d.y());
    e->accept();
    return;
  }
  if (tool_ == Tool::Place || placingMark()) {
    int page;
    QPointF pt;
    if (!pagePointAt(e->position(), page, pt, false)) page = -1;
    hoverPage_ = page;
    hoverPoint_ = pt;
    viewport()->update();
  }
  updateHoverCursor(e->position());
  QAbstractScrollArea::mouseMoveEvent(e);
}

void DocumentView::mouseReleaseEvent(QMouseEvent* e) {
  // A click on a link: the button let go on the link it went down on, without a drag.
  if (e->button() == Qt::LeftButton && pressedLinkPage_ >= 0) {
    const int linkPage = pressedLinkPage_, linkPos = pressedLink_;
    pressedLinkPage_ = -1;
    int page, listPos;
    const bool stayed = (e->position().toPoint() - linkPressPos_).manhattanLength() < QApplication::startDragDistance();
    if (stayed && drag_ == Drag::None && !hasSelection() && linkUnder(e->position(), page, listPos) && page == linkPage &&
        listPos == linkPos) {
      const pdfz::Document::Link link = (*links_->get(page))[std::size_t(listPos)];  // a copy: following it may change the page
      selecting_ = false;
      autoScroll_.stop();
      panning_ = false;
      updateHoverCursor(e->position());
      e->accept();
      emit linkActivated(link);
      return;
    }
  }
  if (drag_ != Drag::None && e->button() == Qt::LeftButton) {
    const bool reshape = dragMoved_ && reshaping();
    const pdfz::Annotation shape = reshape ? reshaped() : pdfz::Annotation{};
    const Drag d = drag_;
    drag_ = Drag::None;
    if (d == Drag::WidenEditor) {
      if (contentEditor_) {
        fitContentEditor();
        contentEditor_->setFocus(Qt::OtherFocusReason);
      }
    } else if ((d == Drag::MoveHandle || (d == Drag::MoveAnnot && moveCalloutBox_)) && reshape) {
      emit annotationReshaped(dragPage_, selIndex_, shape);
    } else if (d == Drag::MoveAnnot && dragMoved_) {
      emit annotationMoved(dragPage_, selIndex_, dragNow_.x() - dragStart_.x(), dragNow_.y() - dragStart_.y());
    } else if (d == Drag::ResizeAnnot && dragMoved_) {
      const pdfz::RectF r = resizedBounds();
      if (r.width() >= 4 && r.height() >= 4) emit annotationResized(dragPage_, selIndex_, r);
    } else if (d == Drag::Create) {
      finishCreate();
    } else if (d == Drag::MoveContent || d == Drag::ResizeContent || d == Drag::RotateContent || d == Drag::MarqueeContent) {
      drag_ = d;  // what the drag did, worked out while it still says
      finishContentDrag();
      drag_ = Drag::None;
    }
    inkPoints_.clear();
    viewport()->update();
    e->accept();
    return;
  }
  if (selecting_ && e->button() == Qt::LeftButton) {
    selecting_ = false;
    autoScroll_.stop();
    if (tool_ == Tool::Markup && isTextMarkupTool(markupTool_) && hasSelection()) {
      markupSelection(markupTool_, markupStyle_);
      clearSelection();
    }
    e->accept();
    return;
  }
  if (panning_ && (e->button() == Qt::LeftButton || e->button() == Qt::MiddleButton)) {
    panning_ = false;
    updateHoverCursor(e->position());
    e->accept();
    return;
  }
  QAbstractScrollArea::mouseReleaseEvent(e);
}

void DocumentView::finishCreate() {
  const auto& doc = renderer_->document();
  if (!doc || dragPage_ < 0) return;
  pdfz::Annotation a;
  const pdfz::RectF box = pdfz::RectF{dragStart_.x(), dragStart_.y(), dragNow_.x(), dragNow_.y()}.normalized();
  const QPointF end = createEnd();
  const pdfz::PointF p0{dragStart_.x(), dragStart_.y()}, p1{end.x(), end.y()};
  switch (markupTool_) {
    case MarkupTool::Callout:
      startTextEdit(dragPage_, -1, newCallout(markupStyle_, p0, p1, dragMoved_, doc->pageSize(dragPage_)));
      return;
    case MarkupTool::TextBox:
    case MarkupTool::FillText: {
      a.kind = pdfz::AnnotKind::FreeText;
      applyStyle(a, markupStyle_);
      if (markupTool_ == MarkupTool::FillText) {
        a.borderWidth = 0;  // typed on the form: no box
        a.hasFill = false;
        a.subject = "Fill Text";
      }
      if (box.width() < 12 || box.height() < 8) {  // a click: a box for a line of text there
        const pdfz::SizeF s = doc->pageSize(dragPage_);
        const double line = QFontMetricsF(fontFor(a.fontName, 1000)).height() / 1000 * a.fontSize;
        // Text on a form starts narrow and grows as it's typed; a text box has a usual width.
        const double wanted = markupTool_ == MarkupTool::FillText ? fillTextMinWidth(a) : 200.0;
        const double w = std::min(wanted, s.width), h = std::min(line + 2 * textBoxPadding(a), s.height);
        // Added text starts where the click was, a little up so the line sits on it.
        const double top = markupTool_ == MarkupTool::FillText ? p0.y - h / 2 : p0.y;
        const double x = std::clamp(p0.x, 0.0, s.width - w), y = std::clamp(top, 0.0, s.height - h);
        a.rect = {x, y, x + w, y + h};
      } else {
        a.rect = box;
      }
      startTextEdit(dragPage_, -1, a);  // added to the document once it has some text
      return;
    }
    case MarkupTool::Rectangle:
    case MarkupTool::Ellipse:
      if (box.width() < 3 || box.height() < 3) return;
      a.kind = markupTool_ == MarkupTool::Rectangle ? pdfz::AnnotKind::Square : pdfz::AnnotKind::Circle;
      applyStyle(a, markupStyle_);
      a.rect = box;
      break;
    case MarkupTool::Line:
    case MarkupTool::Arrow: {
      const double len = std::hypot(p1.x - p0.x, p1.y - p0.y);
      if (len < 3) return;
      a.kind = pdfz::AnnotKind::Ink;  // see AnnotKind::Line
      applyStyle(a, markupStyle_);
      a.subject = markupTool_ == MarkupTool::Line ? "Line" : "Arrow";
      if (markupTool_ == MarkupTool::Arrow) a.ink = arrowStrokes(p0, p1, a.borderWidth);
      else a.ink = {{p0, p1}};
      break;
    }
    case MarkupTool::Pen:
      a.kind = pdfz::AnnotKind::Ink;
      applyStyle(a, markupStyle_);
      a.ink = {inkPoints_};
      if (a.ink[0].size() == 1) a.ink[0].push_back({a.ink[0][0].x + 0.5, a.ink[0][0].y + 0.5});  // a dot
      break;
    default:
      return;
  }
  emit annotationCreated(dragPage_, a);
}

void DocumentView::markupSelection(MarkupTool tool, const MarkupStyle& style) {
  if (!hasSelection()) return;
  const TextPos a = std::min(anchor_, focus_);
  const TextPos b = std::max(anchor_, focus_);
  for (int p = a.page; p <= b.page; ++p) {
    const auto text = text_->get(p);
    if (!text) continue;
    const auto [s0, s1] = selectionOn(p);
    pdfz::Annotation m;
    m.kind = tool == MarkupTool::Highlight ? pdfz::AnnotKind::Highlight
             : tool == MarkupTool::Underline ? pdfz::AnnotKind::Underline
                                             : pdfz::AnnotKind::StrikeOut;
    applyStyle(m, style);
    m.quads = text->selectionRects(s0, s1);
    // The marked text becomes the comment's text, as Acrobat does by default, so the comments
    // list says what was marked (and it can be edited into a real comment).
    m.contents = text->textUtf8(s0, s1);
    if (m.contents.size() > 2000) m.contents.resize(2000);
    if (!m.quads.empty()) emit annotationCreated(p, m);
  }
}

void DocumentView::autoScrollStep() {
  // The button let go without the view hearing of it (another window took the mouse): over.
  if (!selecting_ || !(QGuiApplication::mouseButtons() & Qt::LeftButton)) {
    selecting_ = false;
    autoScroll_.stop();
    return;
  }
  const int y = lastMousePos_.y();
  const int over = y < 0 ? y : (y > viewport()->height() ? y - viewport()->height() : 0);
  if (over == 0) return;
  verticalScrollBar()->setValue(verticalScrollBar()->value() + std::clamp(over, -60, 60));
  extendSelectionTo(lastMousePos_);
}

void DocumentView::updateHoverCursor(QPointF pos) {
  if (contentEditor_ && editorHandleUnder(pos) >= 0) {
    viewport()->setCursor(Qt::SizeHorCursor);
    return;
  }
  if (tool_ == Tool::Edit) {
    const int handle = contentHandleUnder(pos);
    int page, listPos;
    const int oldHover = hoverContentPage_;
    const pdfz::RectF oldRect = hoverContentRect_;
    hoverContentPage_ = -1;
    if (handle == 8) {
      viewport()->setCursor(Qt::CrossCursor);
    } else if (handle >= 0) {
      static const Qt::CursorShape shapes[8] = {Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor,
                                                Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor};
      viewport()->setCursor(shapes[handle]);
    } else if (editAddText_) {
      viewport()->setCursor(Qt::IBeamCursor);
    } else if (contentUnder(pos, page, listPos)) {
      const pdfz::ContentBlock& b = (*content_->get(page))[std::size_t(listPos)];
      const bool selectedText = page == contentPage_ && contentSel_.size() == 1 && contentSel_.front().objects == b.objects &&
                                b.kind == pdfz::ContentBlock::Kind::Text && b.editable;
      viewport()->setCursor(selectedText ? Qt::IBeamCursor : Qt::SizeAllCursor);
      if (b.kind == pdfz::ContentBlock::Kind::Graphic) {
        hoverContentPage_ = page;
        hoverContentRect_ = b.rect;
      }
    } else {
      viewport()->setCursor(Qt::ArrowCursor);
    }
    if (hoverContentPage_ != oldHover || !(hoverContentRect_ == oldRect)) viewport()->update();
    return;
  }
  if (tool_ != Tool::Hand && pointHandleUnder(pos) >= 0) {
    viewport()->setCursor(Qt::CrossCursor);
    return;
  }
  const int corner = tool_ != Tool::Hand ? resizeHandleUnder(pos) : -1;
  if (corner >= 0) {
    static const Qt::CursorShape shapes[8] = {Qt::SizeFDiagCursor, Qt::SizeBDiagCursor, Qt::SizeBDiagCursor,
                                              Qt::SizeFDiagCursor, Qt::SizeVerCursor,   Qt::SizeHorCursor,
                                              Qt::SizeVerCursor,   Qt::SizeHorCursor};
    viewport()->setCursor(shapes[corner]);
    return;
  }
  int page, listPos;
  const bool onAnnot = tool_ != Tool::Hand && annotationUnder(pos, page, listPos);
  int linkPage, linkPos;
  const bool onLink = linkUnder(pos, linkPage, linkPos);
  if (onAnnot) {
    const pdfz::Annotation& a = (*annots_->get(page))[std::size_t(listPos)];
    // Hovering a comment shows its text, as a note's pop-up would.
    const QString tip = QString::fromStdString(a.contents).trimmed();
    if (commentTips_ && !tip.isEmpty() && tool_ == Tool::Select) {
      QString head = QString::fromStdString(a.author);
      if (head.isEmpty()) head = QString::fromLatin1(pdfz::kindName(a.kind));
      QToolTip::showText(viewport()->mapToGlobal(pos.toPoint()),
                         QStringLiteral("<b>%1</b><br>%2").arg(head.toHtmlEscaped(), tip.toHtmlEscaped().replace('\n', "<br>")),
                         viewport());
    }
    if (tool_ == Tool::Select) {
      viewport()->setCursor(canMove(a) ? Qt::SizeAllCursor : Qt::PointingHandCursor);
      return;
    }
  } else if (!onLink) {  // (hiding first would take a link's tip away again: the same text isn't shown anew)
    QToolTip::hideText();
  }
  if (tool_ == Tool::Place) {
    viewport()->setCursor(crossCursor());
    return;
  }
  if (tool_ == Tool::Markup) {
    if (isTextMarkupTool(markupTool_)) viewport()->setCursor(overText(pos) ? Qt::IBeamCursor : Qt::OpenHandCursor);
    else viewport()->setCursor(crossCursor());
    return;
  }
  if (tool_ == Tool::Select) {
    int fieldPage, fieldPos;
    if (fieldUnder(pos, fieldPage, fieldPos)) {
      const pdfz::FormField& f = (*fields_->get(fieldPage))[std::size_t(fieldPos)];
      viewport()->setCursor(f.readOnly ? Qt::ArrowCursor : f.type == pdfz::FieldType::Text ? Qt::IBeamCursor
                                                                                          : Qt::PointingHandCursor);
      const QString tip = QString::fromStdString(f.tooltip).trimmed();
      if (!tip.isEmpty()) QToolTip::showText(viewport()->mapToGlobal(pos.toPoint()), tip.toHtmlEscaped(), viewport());
      return;
    }
  }
  // A link: the hand that clicks, and where it goes.
  if (onLink) {
    viewport()->setCursor(Qt::PointingHandCursor);
    const QString tip = linkTip((*links_->get(linkPage))[std::size_t(linkPos)]);
    QToolTip::showText(viewport()->mapToGlobal(pos.toPoint()), QStringLiteral("<p style='white-space:pre'>%1</p>").arg(tip.toHtmlEscaped()),
                       viewport());  // (on one line, and never read as markup)
    return;
  }
  if (tool_ == Tool::Select && overText(pos)) viewport()->setCursor(Qt::IBeamCursor);
  else viewport()->setCursor(Qt::OpenHandCursor);
}

void DocumentView::setTool(Tool tool) {
  if (tool != Tool::Edit) {
    commitContentEdit();
    clearContentSelection();
  }
  tool_ = tool;
  drag_ = Drag::None;
  if (tool != Tool::Select) clearAnnotationSelection();
  if (tool != Tool::Place) hoverPage_ = -1;
  viewport()->setCursor(tool == Tool::Markup || tool == Tool::Place ? crossCursor() : QCursor(Qt::OpenHandCursor));
  viewport()->update();
}

void DocumentView::setMarkupTool(MarkupTool tool, const MarkupStyle& style) {
  markupTool_ = tool;
  markupStyle_ = style;
  setTool(Tool::Markup);
  hoverPage_ = -1;
}

void DocumentView::contextMenuEvent(QContextMenuEvent* e) {
  int page = currentPage_, listPos = -1, index = -1;
  if (tool_ == Tool::Edit) {
    // What's under the mouse is what the menu is for: selected, unless it already is.
    commitContentEdit();
    if (contentUnder(e->pos(), page, listPos)) {
      const pdfz::ContentBlock& b = (*content_->get(page))[std::size_t(listPos)];
      const bool selected = page == contentPage_ && std::any_of(contentSel_.begin(), contentSel_.end(), [&](const pdfz::ContentBlock& s) {
                              return s.objects == b.objects;
                            });
      if (!selected) {
        contentPage_ = page;
        contentSel_ = {b};
        viewport()->update();
        emit contentSelectionChanged();
      }
    } else {
      QPointF pt;
      if (!pagePointAt(e->pos(), page, pt, true)) page = currentPage_;
    }
    emit contextMenuRequested(e->globalPos(), page, -1);
    return;
  }
  if (annotationUnder(e->pos(), page, listPos)) {
    index = (*annots_->get(page))[std::size_t(listPos)].index;
    selectAnnotation(page, index, false);
  } else {
    QPointF pt;
    if (!pagePointAt(e->pos(), page, pt, true)) page = currentPage_;
  }
  emit contextMenuRequested(e->globalPos(), page, index);
}

double DocumentView::pagePixelsPerPoint(int page) const {
  if (page < 0 || page >= int(pageRects_.size()) || !renderer_->document()) return pixelsPerPoint();
  return pageRects_[std::size_t(page)].width() / std::max(1e-9, renderer_->document()->pageSize(page).width);
}

QPointF DocumentView::toViewport(int page, double x, double y) const {
  const QRectF& pr = pageRects_[std::size_t(page)];
  const double ppp = pagePixelsPerPoint(page);
  return QPointF(pr.left() + x * ppp, pr.top() + y * ppp) - visibleRect().topLeft();
}

QPointF DocumentView::pointOnPage(int page, QPointF vp) const {
  if (page < 0 || page >= int(pageRects_.size())) return {};
  const QPointF c = vp + visibleRect().topLeft();
  return (c - pageRects_[std::size_t(page)].topLeft()) / pagePixelsPerPoint(page);
}

bool DocumentView::annotationUnder(QPointF vp, int& page, int& listPos) const {
  QPointF pt;
  if (!pagePointAt(vp, page, pt, false)) return false;
  const auto list = annots_->get(page);
  if (!list || list->empty()) return false;
  listPos = annotationAt(*list, pt.x(), pt.y(), 4 / pagePixelsPerPoint(page));
  return listPos >= 0;
}

const pdfz::Annotation* DocumentView::selected() const {
  if (selPage_ < 0) return nullptr;
  const auto list = annots_->get(selPage_);
  if (!list) return nullptr;
  for (const pdfz::Annotation& a : *list)
    if (a.index == selIndex_) return &a;
  return nullptr;
}

pdfz::RectF DocumentView::selectedBounds() const {
  const pdfz::Annotation* a = selected();
  return a ? boundsOf(*a) : pdfz::RectF{};
}

bool DocumentView::nudgeSelectedAnnotation(double dx, double dy) {
  const pdfz::Annotation* a = selected();
  if (!a || !canMove(*a) || !renderer_->document()) return false;
  if (drag_ != Drag::None) return true;  // the mouse has it: the key does nothing
  // Not off the page (one that's partly off it already can still come back).
  const pdfz::SizeF s = renderer_->document()->pageSize(selPage_);
  const pdfz::RectF b = boundsOf(*a).normalized();
  if (dx < 0) dx = std::max(dx, std::min(0.0, -b.left));
  if (dx > 0) dx = std::min(dx, std::max(0.0, s.width - b.right));
  if (dy < 0) dy = std::max(dy, std::min(0.0, -b.top));
  if (dy > 0) dy = std::min(dy, std::max(0.0, s.height - b.bottom));
  if (dx != 0 || dy != 0) emit annotationNudged(selPage_, selIndex_, dx, dy);
  return true;
}

pdfz::RectF DocumentView::resizedBounds() const {
  const pdfz::Annotation* a = selected();
  if (!a) return {};
  pdfz::RectF r = a->rect.normalized();
  const pdfz::RectF start = r;
  const double dx = dragNow_.x() - dragStart_.x(), dy = dragNow_.y() - dragStart_.y();
  const int c = resizeCorner_;
  const bool left = c == 0 || c == 2 || c == 7, right = c == 1 || c == 3 || c == 5;
  const bool top = c == 0 || c == 1 || c == 4, bottom = c == 2 || c == 3 || c == 6;
  if (left) r.left += dx;
  if (right) r.right += dx;
  if (top) r.top += dy;
  if (bottom) r.bottom += dy;
  // A stamp (a signature) keeps its shape: the corner follows the larger of the two moves.
  if (a->kind == pdfz::AnnotKind::Stamp && start.width() > 0 && start.height() > 0) {
    const double k = std::max(std::abs(r.width()) / start.width(), std::abs(r.height()) / start.height());
    const double w = start.width() * k, h = start.height() * k;
    if (left) r.left = start.right - w; else r.right = start.left + w;
    if (top) r.top = start.bottom - h; else r.bottom = start.top + h;
  }
  return r.normalized();
}

void DocumentView::placeMark(int page, QPointF pt) {
  const char* subject = markSubject(markupTool_);
  const pdfz::SizeF s = renderer_->document()->pageSize(page);
  const double size = std::max(1.0, markupStyle_.size);
  const double x = std::clamp(pt.x() - size / 2, 0.0, std::max(0.0, s.width - size));
  const double y = std::clamp(pt.y() - size / 2, 0.0, std::max(0.0, s.height - size));
  pdfz::Annotation a;
  a.kind = pdfz::AnnotKind::Stamp;
  a.subject = subject;
  a.color = fromQColor(markupStyle_.color);
  a.rect = {x, y, x + size, y + size};
  emit stampCreated(page, a, markDrawing(subject, markupStyle_.color));
}

void DocumentView::placeDate(int page, QPointF pt) {
  pdfz::Annotation a;
  a.kind = pdfz::AnnotKind::FreeText;
  applyStyle(a, markupStyle_);
  a.borderWidth = 0;
  a.hasFill = false;
  a.subject = "Date";
  a.contents = QLocale::system().toString(QDate::currentDate(), QLocale::ShortFormat).toStdString();
  const QFont font = fontFor(a.fontName, 1000);
  const QFontMetricsF fm(font);
  const double pad = textBoxPadding(a);
  const double w = fm.horizontalAdvance(QString::fromStdString(a.contents)) / 1000 * a.fontSize + 2 * pad + 2;
  const double h = fm.height() / 1000 * a.fontSize + 2 * pad;
  const pdfz::SizeF s = renderer_->document()->pageSize(page);
  const double x = std::clamp(pt.x(), 0.0, std::max(0.0, s.width - w));
  const double y = std::clamp(pt.y() - h / 2, 0.0, std::max(0.0, s.height - h));
  a.rect = {x, y, x + w, y + h};
  emit annotationCreated(page, a);
}

void DocumentView::startPlacing(const pdfz::Annotation& stamp, const pdfz::StampDrawing& drawing,
                                const QImage& preview, QSizeF size) {
  commitTextEdit();
  commitFieldEdit();
  placeStamp_ = stamp;
  placeDrawing_ = drawing;
  placePreview_ = preview;
  placeSize_ = size;
  if (tool_ != Tool::Place) hoverPage_ = -1;  // a new size while placing: the preview stays put
  setTool(Tool::Place);
  viewport()->update();
}

int DocumentView::resizeHandleUnder(QPointF vp) const {
  const pdfz::Annotation* a = selected();
  if (!a || !canResize(*a)) return -1;
  const QRectF r = toViewport(selPage_, a->rect.normalized());
  const QPointF c = r.center();
  const QPointF handles[] = {r.topLeft(),           r.topRight(),         r.bottomLeft(),          r.bottomRight(),
                             QPointF(c.x(), r.top()), QPointF(r.right(), c.y()), QPointF(c.x(), r.bottom()), QPointF(r.left(), c.y())};
  const int n = a->kind == pdfz::AnnotKind::Stamp ? 4 : 8;
  for (int i = 0; i < n; ++i)
    if (std::abs(vp.x() - handles[i].x()) <= 6 && std::abs(vp.y() - handles[i].y()) <= 6) return i;
  return -1;
}

std::vector<pdfz::PointF> DocumentView::pointHandles(const pdfz::Annotation& a) const {
  if (isLineOrArrow(a)) return {a.ink[0][0], a.ink[0][1]};
  if (a.isCallout()) return {a.callout[0], a.callout[1]};
  return {};
}

int DocumentView::pointHandleUnder(QPointF vp) const {
  const pdfz::Annotation* a = selected();
  if (!a) return -1;
  const std::vector<pdfz::PointF> pts = pointHandles(*a);
  for (int i = int(pts.size()) - 1; i >= 0; --i)  // the tip first (it's drawn last)
    if (QLineF(vp, toViewport(selPage_, pts[std::size_t(i)].x, pts[std::size_t(i)].y)).length() <= 6.5) return i;
  return -1;
}

bool DocumentView::reshaping() const {
  const pdfz::Annotation* a = selected();
  if (!a || !dragMoved_) return false;
  return drag_ == Drag::MoveHandle || (drag_ == Drag::MoveAnnot && moveCalloutBox_) ||
         (drag_ == Drag::ResizeAnnot && a->isCallout());
}

pdfz::Annotation DocumentView::reshaped() const {
  const pdfz::Annotation* s = selected();
  if (!s) return {};
  pdfz::Annotation a = *s;
  const double dx = dragNow_.x() - dragStart_.x(), dy = dragNow_.y() - dragStart_.y();
  if (drag_ == Drag::MoveHandle) {
    const std::vector<pdfz::PointF> pts = pointHandles(a);
    const int h = resizeCorner_;
    if (h < 0 || h >= int(pts.size())) return a;
    const pdfz::PointF other = pts[std::size_t(1 - h)];
    pdfz::PointF p{pts[std::size_t(h)].x + dx, pts[std::size_t(h)].y + dy};
    if (snapShift_) p = snapTo45(other, p);
    if (renderer_->document()) {
      const pdfz::SizeF size = renderer_->document()->pageSize(selPage_);
      p = snapShift_ ? alongOntoPage(other, p, size)
                     : pdfz::PointF{std::clamp(p.x, 0.0, size.width), std::clamp(p.y, 0.0, size.height)};
    }
    if (isLineOrArrow(a)) {
      if (h == 0) setLineEnds(a, p, pts[1]);
      else setLineEnds(a, pts[0], p);
    } else if (a.isCallout()) {
      a.callout[std::size_t(h)] = p;
      fitCallout(a);
    }
  } else if (drag_ == Drag::MoveAnnot && moveCalloutBox_ && a.isCallout()) {
    a.rect = {a.rect.left + dx, a.rect.top + dy, a.rect.right + dx, a.rect.bottom + dy};
    a.callout[1] = {a.callout[1].x + dx, a.callout[1].y + dy};
    fitCallout(a);
  } else if (drag_ == Drag::ResizeAnnot) {
    a.rect = resizedBounds();
    fitCallout(a);
  }
  return a;
}

QPointF DocumentView::createEnd() const {
  if (!snapShift_ || (markupTool_ != MarkupTool::Line && markupTool_ != MarkupTool::Arrow)) return dragNow_;
  const pdfz::PointF from{dragStart_.x(), dragStart_.y()};
  pdfz::PointF p = snapTo45(from, {dragNow_.x(), dragNow_.y()});
  if (renderer_->document()) p = alongOntoPage(from, p, renderer_->document()->pageSize(dragPage_));
  return {p.x, p.y};
}

void DocumentView::paintGhost(QPainter& p, int page, const pdfz::Annotation& a, double opacity) const {
  if (page < 0 || page >= int(pageRects_.size())) return;
  const double ppp = pagePixelsPerPoint(page);
  p.save();
  p.setOpacity(opacity * a.opacity);
  const QColor c = toQColor(a.color);
  const double w = a.borderWidth * ppp;
  QPen pen(c, std::max(1.0, w), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  p.setPen(pen);
  p.setBrush(Qt::NoBrush);
  auto poly = [&](const std::vector<pdfz::PointF>& pts) {
    QPolygonF out;
    for (const pdfz::PointF& pt : pts) out << toViewport(page, pt.x, pt.y);
    return out;
  };
  switch (a.kind) {
    case pdfz::AnnotKind::Ink:
    case pdfz::AnnotKind::Line:
      for (const auto& stroke : a.ink) p.drawPolyline(poly(stroke));
      break;
    case pdfz::AnnotKind::Square:
    case pdfz::AnnotKind::Circle: {
      const QRectF r = toViewport(page, a.rect.normalized()).adjusted(w / 2, w / 2, -w / 2, -w / 2);
      if (a.hasFill) p.setBrush(toQColor(a.fill));
      if (w <= 0) p.setPen(Qt::NoPen);
      if (a.kind == pdfz::AnnotKind::Square) {
        pen.setJoinStyle(Qt::MiterJoin);
        if (w > 0) p.setPen(pen);
        p.drawRect(r);
      } else {
        p.drawEllipse(r);
      }
      break;
    }
    case pdfz::AnnotKind::FreeText: {
      const QRectF r = toViewport(page, a.rect.normalized());
      if (a.hasFill) p.fillRect(r, toQColor(a.fill));
      if (w > 0) {
        p.setPen(QPen(c, w, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
        p.drawRect(r.adjusted(w / 2, w / 2, -w / 2, -w / 2));
      }
      if (a.isCallout()) {
        p.setPen(QPen(c, std::max(1.0, a.borderWidth) * ppp, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const auto [h1, h2] = calloutHead(a);
        p.drawPolyline(poly({a.callout[2], a.callout[1], a.callout[0]}));
        p.drawPolyline(poly({h1, a.callout[0], h2}));
      }
      break;
    }
    default:
      break;
  }
  p.restore();
}

bool DocumentView::selectedAnnotation(int& page, int& index) const {
  if (selPage_ < 0 || !selected()) return false;
  page = selPage_;
  index = selIndex_;
  return true;
}

void DocumentView::selectAnnotation(int page, int index, bool scrollIntoView) {
  if (selPage_ == page && selIndex_ == index && !scrollIntoView) return;
  selPage_ = page;
  selIndex_ = index;
  if (scrollIntoView && selected()) ensureVisible(page, selectedBounds());
  viewport()->update();
  emit annotationSelectionChanged(page, index);
}

void DocumentView::clearAnnotationSelection() {
  if (selPage_ < 0) return;
  selPage_ = selIndex_ = -1;
  drag_ = Drag::None;
  viewport()->update();
  emit annotationSelectionChanged(-1, -1);
}

void DocumentView::annotationsChanged(int page) {
  if (page == selPage_ && !selected()) clearAnnotationSelection();
  viewport()->update();
}

void DocumentView::paintOverlays(QPainter& p) {
  p.setCompositionMode(QPainter::CompositionMode_SourceOver);
  p.setRenderHint(QPainter::Antialiasing);
  const QColor accent = palette().color(QPalette::Highlight);
  if (tool_ == Tool::Edit) paintContent(p);

  // The selected comment: a dashed frame, with handles on its corners and sides if it can be
  // resized; round ones on a line's ends and a callout's tip and knee (no frame for a line).
  // While it's dragged, it's drawn where it's going.
  if (const pdfz::Annotation* sel = selected()) {
    const double dx = dragNow_.x() - dragStart_.x(), dy = dragNow_.y() - dragStart_.y();
    pdfz::Annotation shown = *sel;
    bool ghost = false;
    if (reshaping()) {
      shown = reshaped();
      ghost = true;
    } else if (drag_ == Drag::MoveAnnot && dragMoved_) {
      shown = translated(*sel, dx, dy);
      ghost = true;
    } else if (drag_ == Drag::ResizeAnnot && dragMoved_) {
      shown.rect = resizedBounds();
      ghost = true;
    }
    if (ghost) paintGhost(p, selPage_, shown);
    if (!isLineOrArrow(shown)) {
      QRectF r = toViewport(selPage_, boundsOf(shown));
      r.adjust(-3, -3, 3, 3);
      p.setPen(QPen(accent, 1.5, Qt::DashLine));
      p.setBrush(Qt::NoBrush);
      p.drawRect(r);
    }
    if (canResize(shown)) {
      p.setPen(QPen(accent, 1));
      p.setBrush(Qt::white);
      const QRectF ar = toViewport(selPage_, shown.rect.normalized());
      const QPointF c = ar.center();
      std::vector<QPointF> hs{ar.topLeft(), ar.topRight(), ar.bottomLeft(), ar.bottomRight()};
      if (shown.kind != pdfz::AnnotKind::Stamp)
        hs.insert(hs.end(), {QPointF(c.x(), ar.top()), QPointF(ar.right(), c.y()), QPointF(c.x(), ar.bottom()),
                             QPointF(ar.left(), c.y())});
      for (QPointF h : hs) p.drawRect(QRectF(h.x() - 4, h.y() - 4, 8, 8));
    }
    p.setPen(QPen(accent, 1.5));
    p.setBrush(Qt::white);
    for (const pdfz::PointF& h : pointHandles(shown)) p.drawEllipse(toViewport(selPage_, h.x, h.y), 4.5, 4.5);
  }

  // The stamp about to be placed, under the mouse.
  if (tool_ == Tool::Place && hoverPage_ >= 0 && hoverPage_ < int(pageRects_.size()) && !placePreview_.isNull()) {
    const double w = placeSize_.width(), h = placeSize_.height();
    const QRectF r = toViewport(hoverPage_, pdfz::RectF{hoverPoint_.x() - w / 2, hoverPoint_.y() - h / 2,
                                                        hoverPoint_.x() + w / 2, hoverPoint_.y() + h / 2});
    p.setOpacity(0.75);
    p.drawImage(r, placePreview_);
    p.setOpacity(1);
    p.setPen(QPen(accent, 1, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r);
  }

  // The check mark (cross, dot) about to be placed.
  if (placingMark() && hoverPage_ >= 0 && hoverPage_ < int(pageRects_.size())) {
    const double size = std::max(1.0, markupStyle_.size);
    const QRectF r = toViewport(hoverPage_, pdfz::RectF{hoverPoint_.x() - size / 2, hoverPoint_.y() - size / 2,
                                                        hoverPoint_.x() + size / 2, hoverPoint_.y() + size / 2});
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(r.topLeft());
    p.scale(r.width() / 100, r.height() / 100);
    p.setOpacity(0.55);
    p.fillPath(markShape(markSubject(markupTool_)), markupStyle_.color);
    p.restore();
  }

  // The form field with the keyboard.
  if (const pdfz::FormField* f = focusedField(); f && !fieldEditor_) {
    p.setPen(QPen(palette().color(QPalette::Text), 1, Qt::DotLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(toViewport(focusPage_, f->rect).adjusted(-2, -2, 2, 2));
  }

  // The text box being typed in: its fill and border (the editor over it shows the text).
  if (editor_ && editPage_ >= 0 && editPage_ < int(pageRects_.size())) {
    const QRectF r = toViewport(editPage_, editAnnot_.rect.normalized());
    const double ppp = pagePixelsPerPoint(editPage_);
    p.setOpacity(editAnnot_.opacity);
    if (editAnnot_.isCallout()) {  // its box and leader
      paintGhost(p, editPage_, editAnnot_, 1.0);
    } else if (editAnnot_.hasFill) {
      p.fillRect(r, toQColor(editAnnot_.fill));
    }
    if (editAnnot_.borderWidth > 0 && !editAnnot_.isCallout()) {
      const double w = editAnnot_.borderWidth * ppp;
      p.setPen(QPen(toQColor(editAnnot_.color), w, Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin));
      p.setBrush(Qt::NoBrush);
      p.drawRect(r.adjusted(w / 2, w / 2, -w / 2, -w / 2));
    }
    p.setOpacity(1);
    p.setPen(QPen(accent, 1, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r.adjusted(-3, -3, 3, 3));
  }

  // The markup being drawn, as it will look.
  if (drag_ == Drag::Create && dragPage_ >= 0) {
    const double ppp = pagePixelsPerPoint(dragPage_);
    QColor c = markupStyle_.color;
    QPen pen(c, std::max(1.0, markupStyle_.width * ppp), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.setOpacity(markupStyle_.opacity);
    if (markupStyle_.fill.isValid() && usesFill(markupTool_) && markupTool_ != MarkupTool::TextBox)
      p.setBrush(markupStyle_.fill);
    const QPointF end = createEnd();
    const QPointF a = toViewport(dragPage_, dragStart_.x(), dragStart_.y());
    const QPointF b = toViewport(dragPage_, end.x(), end.y());
    switch (markupTool_) {
      case MarkupTool::Callout:
        if (renderer_->document()) {
          const pdfz::Annotation callout = newCallout(markupStyle_, {dragStart_.x(), dragStart_.y()}, {end.x(), end.y()},
                                                      dragMoved_, renderer_->document()->pageSize(dragPage_));
          p.setOpacity(1);
          paintGhost(p, dragPage_, callout, 0.8);
        }
        break;
      case MarkupTool::Rectangle: {
        pen.setJoinStyle(Qt::MiterJoin);
        p.setPen(pen);
        const double w = pen.widthF() / 2;
        p.drawRect(QRectF(a, b).normalized().adjusted(w, w, -w, -w));
        break;
      }
      case MarkupTool::Ellipse: {
        const double w = pen.widthF() / 2;
        p.drawEllipse(QRectF(a, b).normalized().adjusted(w, w, -w, -w));
        break;
      }
      case MarkupTool::Line: p.drawLine(a, b); break;
      case MarkupTool::Arrow:
        for (const auto& stroke : arrowStrokes({dragStart_.x(), dragStart_.y()}, {end.x(), end.y()}, markupStyle_.width)) {
          QPolygonF poly;
          for (const pdfz::PointF& pt : stroke) poly << toViewport(dragPage_, pt.x, pt.y);
          p.drawPolyline(poly);
        }
        break;
      case MarkupTool::TextBox:
        p.setPen(QPen(c, 1, Qt::DashLine));
        p.drawRect(QRectF(a, b).normalized());
        break;
      case MarkupTool::Pen: {
        QPolygonF poly;
        for (const pdfz::PointF& pt : inkPoints_) poly << toViewport(dragPage_, pt.x, pt.y);
        p.drawPolyline(poly);
        break;
      }
      default: break;
    }
    p.setOpacity(1);
  }
}

// ---------------------------------------------------------------------------------------------
// Typing in a text box

void DocumentView::startTextEdit(int page, int index, const pdfz::Annotation& a) {
  commitTextEdit();
  if (page < 0 || page >= int(pageRects_.size())) return;
  editPage_ = page;
  editIndex_ = index;
  editAnnot_ = a;
  editAnnot_.rect = a.rect.normalized();
  editAnnot_.hidden = false;
  editOriginal_ = editAnnot_;
  editAutoWidth_ = a.kind == pdfz::AnnotKind::FreeText && (a.subject == "Fill Text" || a.subject == "Date");
  editMinWidth_ = editAutoWidth_ ? std::min(fillTextMinWidth(editAnnot_), editAnnot_.rect.width()) : 0;
  const quint64 gen = ++editGeneration_;
  editor_ = new InlineTextEdit(viewport());
  editor_->setAutoWidth(editAutoWidth_);
  editor_->setPlainText(QString::fromStdString(a.contents));
  connect(editor_, &InlineTextEdit::finished, this, [this, gen] {
    if (gen == editGeneration_) commitTextEdit();
  }, Qt::QueuedConnection);
  connect(editor_, &InlineTextEdit::heightNeeded, this, [this, gen] {
    if (gen == editGeneration_) fitEditorHeight();
  });
  layoutEditor(true);
  editor_->show();
  editor_->setFocus(Qt::OtherFocusReason);
  editor_->moveCursor(QTextCursor::End);
  ensureVisible(page, editAnnot_.rect);
  fitEditorHeight();
  viewport()->update();
  emit textEditStarted();
}

void DocumentView::commitTextEdit() {
  if (!editor_) return;
  InlineTextEdit* ed = editor_;
  editor_ = nullptr;
  ++editGeneration_;
  editAnnot_.contents = ed->toPlainText().toStdString();
  const pdfz::Annotation& o = editOriginal_;
  const pdfz::Annotation& n = editAnnot_;
  const bool changed = n.contents != o.contents || std::abs(n.rect.bottom - o.rect.bottom) > 0.01 ||
                       std::abs(n.rect.right - o.rect.right) > 0.01 ||
                       n.color != o.color || n.hasFill != o.hasFill || (n.hasFill && n.fill != o.fill) ||
                       n.opacity != o.opacity || n.borderWidth != o.borderWidth || n.fontSize != o.fontSize ||
                       n.fontName != o.fontName || n.textColor != o.textColor || n.align != o.align;
  if (ed->hasFocus()) setFocus();  // the keyboard comes back to the pages, unless it went elsewhere
  ed->hide();
  ed->deleteLater();
  const int page = editPage_, index = editIndex_;
  editPage_ = editIndex_ = -1;
  viewport()->update();
  emit textEditFinished(page, index, editAnnot_, changed);
}

void DocumentView::restyleTextEdit(const StyleChange& change) {
  if (!editor_) return;
  applyStyleChange(editAnnot_, change);
  layoutEditor(true);
  fitEditorHeight();
  viewport()->update();
}

void DocumentView::layoutEditor(bool restyle) {
  if (!editor_) return;
  if (editPage_ < 0 || editPage_ >= int(pageRects_.size())) {
    editor_->hide();
    return;
  }
  const QRectF r = toViewport(editPage_, editAnnot_.rect);
  editor_->setGeometry(QRect(QPoint(int(std::floor(r.left())), int(std::floor(r.top()))),
                             QPoint(int(std::ceil(r.right())) - 1, int(std::ceil(r.bottom())) - 1)));
  if (!restyle) return;
  const double ppp = pagePixelsPerPoint(editPage_);
  QFont font = fontFor(editAnnot_.fontName, 10);
  font.setPointSizeF(std::max(0.5, editAnnot_.fontSize * ppp * 72.0 / logicalDpiY()));  // fractional sizes too
  QColor text = toQColor(editAnnot_.textColor);
  text.setAlphaF(float(editAnnot_.opacity));
  editor_->setLook(font, text, editAnnot_.align, textBoxPadding(editAnnot_) * ppp);
}

// The box grows downwards to fit the text (it doesn't shrink below where it started).
void DocumentView::fitEditorHeight() {
  if (!editor_ || editPage_ < 0 || !renderer_->document()) return;
  const double ppp = pagePixelsPerPoint(editPage_);
  const pdfz::SizeF page = renderer_->document()->pageSize(editPage_);
  bool changed = false;
  if (editAutoWidth_) {
    // As wide as the longest line, with room for the caret, up to the page's edge, where the
    // text starts to wrap.
    const double pad = textBoxPadding(editAnnot_);
    const double slack = editAnnot_.fontSize * 0.6;
    const double wanted = std::max(editMinWidth_, editor_->textWidth() / ppp + 2 * pad + slack);
    const double room = std::max(editMinWidth_, page.width - editAnnot_.rect.left);
    const double width = std::min(wanted, room);
    editor_->setAutoWidth(wanted <= room);
    if (std::abs(editAnnot_.rect.left + width - editAnnot_.rect.right) >= 0.01) {
      editAnnot_.rect.right = editAnnot_.rect.left + width;
      changed = true;
    }
  }
  const double needed = editor_->contentHeight() / ppp;
  const double height = std::max(editOriginal_.rect.height(), needed);
  const double bottom = std::min(page.height, editAnnot_.rect.top + height);
  if (std::abs(bottom - editAnnot_.rect.bottom) >= 0.01) {
    editAnnot_.rect.bottom = bottom;
    changed = true;
  }
  if (!changed) return;
  fitCallout(editAnnot_);  // its leader still meets the box in the middle of a side
  layoutEditor(false);
  viewport()->update();
}

// ---------------------------------------------------------------------------------------------
// Edit PDF

void DocumentView::setEditAddText(bool on) {
  editAddText_ = on;
  if (on) clearContentSelection();
  updateHoverCursor(viewport()->mapFromGlobal(QCursor::pos()));
}

void DocumentView::contentChanged(int page) {
  // The selected blocks may have changed: found again by their objects.
  if (page == contentPage_) {
    std::vector<int> objs = contentSelectionObjects();
    contentSel_.clear();
    contentPage_ = -1;
    selectContentObjects(page, objs);
  }
  hoverContentPage_ = -1;
  viewport()->update();
}

bool DocumentView::selectedContent(int& page, pdfz::ContentBlock& block) const {
  if (contentPage_ < 0 || contentSel_.size() != 1) return false;
  page = contentPage_;
  block = contentSel_.front();
  return true;
}

void DocumentView::selectContentAt(int page, pdfz::PointF pt) {
  const auto list = content_->get(page);
  const int i = blockAt(*list, pt.x, pt.y, 1);
  if (i < 0) {
    clearContentSelection();
    return;
  }
  contentPage_ = page;
  contentSel_ = {(*list)[std::size_t(i)]};
  viewport()->update();
  emit contentSelectionChanged();
}

void DocumentView::selectContentObjects(int page, const std::vector<int>& objects) {
  std::vector<pdfz::ContentBlock> found;
  for (const pdfz::ContentBlock& b : *content_->get(page))
    if (std::any_of(b.objects.begin(), b.objects.end(),
                    [&](int o) { return std::find(objects.begin(), objects.end(), o) != objects.end(); }))
      found.push_back(b);
  if (found.empty()) {
    clearContentSelection();
    return;
  }
  contentPage_ = page;
  contentSel_ = std::move(found);
  viewport()->update();
  emit contentSelectionChanged();
}

void DocumentView::clearContentSelection() {
  if (contentPage_ < 0) return;
  contentPage_ = -1;
  contentSel_.clear();
  viewport()->update();
  emit contentSelectionChanged();
}

QString DocumentView::contentSelectionText() const {
  QStringList parts;
  for (const pdfz::ContentBlock& b : contentSel_)
    if (b.kind == pdfz::ContentBlock::Kind::Text && !b.text.empty()) parts << QString::fromStdString(b.text);
  return parts.join(QLatin1Char('\n'));
}

void DocumentView::selectAllContent(int page) {
  const auto list = content_->get(page);
  if (list->empty()) {
    clearContentSelection();
    return;
  }
  contentPage_ = page;
  contentSel_ = *list;
  viewport()->update();
  emit contentSelectionChanged();
}

void DocumentView::deleteContentSelection() {
  if (contentPage_ < 0) return;
  const int page = contentPage_;
  const std::vector<int> objs = contentSelectionObjects();
  clearContentSelection();
  emit contentDeleteRequested(page, objs);
}

pdfz::RectF DocumentView::contentSelectionRect() const {
  pdfz::RectF r;
  for (const pdfz::ContentBlock& b : contentSel_) r = r.united(b.rect);
  // A line has no width or height: still something to hold.
  if (r.width() < 1) r.right = r.left + 1;
  if (r.height() < 1) r.bottom = r.top + 1;
  return r;
}

std::vector<int> DocumentView::contentSelectionObjects() const {
  std::vector<int> out;
  for (const pdfz::ContentBlock& b : contentSel_) out.insert(out.end(), b.objects.begin(), b.objects.end());
  return out;
}

pdfz::PointF DocumentView::contentSelectionCenter() const {
  const pdfz::RectF r = contentSelectionRect();
  return {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
}

void DocumentView::transformContentSelection(const pdfz::Affine& m, const QString& label) {
  if (contentPage_ < 0) return;
  emit contentTransformed(contentPage_, contentSelectionObjects(), m, label);
}

bool DocumentView::contentHandlesShown() const {
  // One block of text is typed in, not stretched.
  return contentPage_ >= 0 && !(contentSel_.size() == 1 && contentSel_.front().kind == pdfz::ContentBlock::Kind::Text);
}

bool DocumentView::contentUnder(QPointF vp, int& page, int& listPos) const {
  QPointF pt;
  if (!pagePointAt(vp, page, pt, false)) return false;
  listPos = blockAt(*content_->get(page), pt.x(), pt.y(), 2 / pagePixelsPerPoint(page));
  return listPos >= 0;
}

namespace {

// The handles round a rect (viewport), from the top left clockwise, and the turning one.
std::array<QPointF, 9> handlePoints(const QRectF& r) {
  const double cx = r.center().x(), cy = r.center().y();
  return {r.topLeft(), QPointF(cx, r.top()), r.topRight(), QPointF(r.right(), cy), r.bottomRight(),
          QPointF(cx, r.bottom()), r.bottomLeft(), QPointF(r.left(), cy), QPointF(cx, r.top() - 22)};
}

}  // namespace

int DocumentView::contentHandleUnder(QPointF vp) const {
  if (!contentHandlesShown()) return -1;
  const auto pts = handlePoints(toViewport(contentPage_, contentSelectionRect()).adjusted(-1.5, -1.5, 1.5, 1.5));
  for (int i = 8; i >= 0; --i)
    if (std::abs(vp.x() - pts[std::size_t(i)].x()) <= 6 && std::abs(vp.y() - pts[std::size_t(i)].y()) <= 6) return i;
  return -1;
}

pdfz::Affine DocumentView::contentDragAffine() const {
  const double dx = dragNow_.x() - dragStart_.x(), dy = dragNow_.y() - dragStart_.y();
  if (drag_ == Drag::MoveContent) return pdfz::Affine::translate(dx, dy);
  const pdfz::RectF r = contentSelectionRect();
  if (drag_ == Drag::RotateContent) {
    const pdfz::PointF c{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    double deg = (std::atan2(dragNow_.y() - c.y, dragNow_.x() - c.x) - std::atan2(dragStart_.y() - c.y, dragStart_.x() - c.x)) *
                 180 / std::numbers::pi;
    if (dragShift_) deg = std::round(deg / 15) * 15;  // Shift: in steps of 15 degrees
    return pdfz::Affine::rotate(deg, c);
  }
  if (drag_ != Drag::ResizeContent) return {};
  // The edges the handle holds move with it; the others stay.
  const int h = resizeCorner_;
  const bool left = h == 0 || h == 6 || h == 7, right = h == 2 || h == 3 || h == 4;
  const bool top = h == 0 || h == 1 || h == 2, bottom = h == 4 || h == 5 || h == 6;
  pdfz::RectF n = r;
  if (left) n.left = std::min(r.right - 2, r.left + dx);
  if (right) n.right = std::max(r.left + 2, r.right + dx);
  if (top) n.top = std::min(r.bottom - 2, r.top + dy);
  if (bottom) n.bottom = std::max(r.top + 2, r.bottom + dy);
  // A corner keeps the shape (Shift: it doesn't), scaled by how far the mouse went along the
  // diagonal.
  const bool corner = (left || right) && (top || bottom);
  if (corner && !dragShift_ && r.width() > 0 && r.height() > 0) {
    const double ax = right ? 1 : -1, ay = bottom ? 1 : -1;
    const double k = std::max(2 / std::min(r.width(), r.height()),
                              1 + (dx * ax * r.width() + dy * ay * r.height()) / (r.width() * r.width() + r.height() * r.height()));
    if (left) n.left = r.right - r.width() * k; else n.right = r.left + r.width() * k;
    if (top) n.top = r.bottom - r.height() * k; else n.bottom = r.top + r.height() * k;
  }
  const double sx = n.width() / r.width(), sy = n.height() / r.height();
  return {sx, 0, 0, sy, n.left - r.left * sx, n.top - r.top * sy};
}

QPolygonF DocumentView::contentOutline(int page, const pdfz::RectF& r, const pdfz::Affine& m) const {
  QPolygonF poly;
  for (pdfz::PointF c : {pdfz::PointF{r.left, r.top}, pdfz::PointF{r.right, r.top}, pdfz::PointF{r.right, r.bottom},
                         pdfz::PointF{r.left, r.bottom}}) {
    const pdfz::PointF q = m.map(c);
    poly << toViewport(page, q.x, q.y);
  }
  return poly;
}

void DocumentView::editPress(QMouseEvent* e) {
  const QPointF pos = e->position();
  e->accept();
  dragShift_ = e->modifiers() & Qt::ShiftModifier;
  const int handle = contentHandleUnder(pos);
  if (handle >= 0) {
    drag_ = handle == 8 ? Drag::RotateContent : Drag::ResizeContent;
    dragPage_ = contentPage_;
    resizeCorner_ = handle;
    dragStart_ = dragNow_ = pointOnPage(contentPage_, pos);
    dragMoved_ = false;
    return;
  }
  int page;
  QPointF pt;
  if (editAddText_) {
    if (pagePointAt(pos, page, pt, false)) {
      editAddText_ = false;
      emit editAddTextEnded();
      startNewText(page, pt);
    }
    return;
  }
  int listPos;
  if (contentUnder(pos, page, listPos)) {
    const pdfz::ContentBlock& b = (*content_->get(page))[std::size_t(listPos)];
    auto it = page == contentPage_ ? std::find_if(contentSel_.begin(), contentSel_.end(),
                                                  [&](const pdfz::ContentBlock& s) { return s.objects == b.objects; })
                                   : contentSel_.end();
    const bool wasSelected = it != contentSel_.end();
    if (dragShift_) {  // Shift: one more, or one less
      if (page != contentPage_) contentSel_.clear();
      contentPage_ = page;
      if (wasSelected) contentSel_.erase(it);
      else contentSel_.push_back(b);
      if (contentSel_.empty()) contentPage_ = -1;
      viewport()->update();
      emit contentSelectionChanged();
      return;
    }
    editPressWasSelected_ = wasSelected && contentSel_.size() == 1;
    if (!wasSelected) {
      contentPage_ = page;
      contentSel_ = {b};
      emit contentSelectionChanged();
    }
    drag_ = Drag::MoveContent;
    dragPage_ = page;
    dragStart_ = dragNow_ = pointOnPage(page, pos);
    dragMoved_ = false;
    viewport()->update();
    return;
  }
  // Empty space: a box around what to select.
  if (!dragShift_) clearContentSelection();
  if (pagePointAt(pos, page, pt, false)) {
    drag_ = Drag::MarqueeContent;
    dragPage_ = page;
    dragStart_ = dragNow_ = pt;
    dragMoved_ = false;
  }
}

void DocumentView::finishContentDrag() {
  const Drag d = drag_;
  if (d == Drag::MarqueeContent) {
    if (!dragMoved_) return;
    const pdfz::RectF area = pdfz::RectF{dragStart_.x(), dragStart_.y(), dragNow_.x(), dragNow_.y()}.normalized();
    const auto list = content_->get(dragPage_);
    std::vector<pdfz::ContentBlock> picked;
    for (int i : blocksIn(*list, area)) picked.push_back((*list)[std::size_t(i)]);
    if (dragShift_ && dragPage_ == contentPage_)
      for (pdfz::ContentBlock& b : picked)
        if (std::none_of(contentSel_.begin(), contentSel_.end(), [&](const pdfz::ContentBlock& s) { return s.objects == b.objects; }))
          contentSel_.push_back(b);
    if (!dragShift_ || dragPage_ != contentPage_) contentSel_ = std::move(picked);
    contentPage_ = contentSel_.empty() ? -1 : dragPage_;
    viewport()->update();
    emit contentSelectionChanged();
    return;
  }
  if (d == Drag::MoveContent && !dragMoved_) {
    // A click on the one selected block of text: type in it.
    if (editPressWasSelected_ && contentSel_.size() == 1 && contentSel_.front().kind == pdfz::ContentBlock::Kind::Text &&
        contentSel_.front().editable)
      emit contentEditRequested(dragPage_, contentSel_.front());
    return;
  }
  if (!dragMoved_ || contentPage_ < 0) return;
  const QString label = d == Drag::MoveContent ? tr("Move") : d == Drag::RotateContent ? tr("Rotate") : tr("Resize");
  emit contentTransformed(contentPage_, contentSelectionObjects(), contentDragAffine(), label);
}

void DocumentView::startNewText(int page, QPointF pt) {
  TextEditing t;
  t.page = page;
  t.isNew = true;
  t.style = editNewStyle_;
  t.style.text.clear();
  t.lineSpacing = t.style.size * 1.2;
  // The click is where the text's top-left goes.
  const double ascent = QFontMetricsF(qtFont(t.style.font, 1000)).ascent() / 1000 * t.style.size;
  t.origin = {pt.x(), pt.y() + ascent};
  t.block.rect = {pt.x(), pt.y(), pt.x() + 1, pt.y() + t.lineSpacing};
  startContentEdit(t);
}

void DocumentView::startContentEdit(const TextEditing& e) {
  commitContentEdit();
  if (e.page < 0 || e.page >= int(pageRects_.size())) return;
  editing_ = e;
  contentPage_ = -1;
  contentSel_.clear();
  const quint64 gen = ++contentGeneration_;
  contentEditor_ = new InlineTextEdit(viewport());
  contentEditor_->setAutoWidth(e.width <= 0);
  connect(contentEditor_, &InlineTextEdit::finished, this, [this, gen] {
    // Not while a side of its box is dragged (the click took the keyboard): it gets it back.
    if (gen == contentGeneration_ && drag_ != Drag::WidenEditor) commitContentEdit();
  }, Qt::QueuedConnection);
  connect(contentEditor_, &InlineTextEdit::heightNeeded, this, [this, gen] {
    if (gen == contentGeneration_) fitContentEditor();
  });
  connect(contentEditor_, &QTextEdit::cursorPositionChanged, this, [this, gen] {
    if (gen == contentGeneration_) emit contentEditStyleChanged();
  });
  layoutContentEditor(true);
  fillDocument(contentEditor_->document(), e.original, pagePixelsPerPoint(e.page), logicalDpiY());
  layoutContentEditor(true);  // the line height and alignment, for the paragraphs just made
  contentEditor_->moveCursor(QTextCursor::End);
  if (e.original.empty())  // what's typed takes the style
    contentEditor_->setCurrentCharFormat(charFormat(e.style, pagePixelsPerPoint(e.page), logicalDpiY()));
  contentEditor_->show();
  contentEditor_->setFocus(Qt::OtherFocusReason);
  fitContentEditor();
  viewport()->update();
  emit contentEditStarted();
}

void DocumentView::commitContentEdit() {
  if (!contentEditor_) return;
  InlineTextEdit* ed = contentEditor_;
  contentEditor_ = nullptr;
  ++contentGeneration_;
  const RichText text = richFromDocument(ed->document());
  if (ed->hasFocus()) setFocus();
  ed->hide();
  ed->deleteLater();
  viewport()->update();
  const TextEditing e = editing_;
  emit contentEditFinished(e, text);
}

RichRun DocumentView::contentEditStyle() const {
  if (!contentEditor_) return editNewStyle_;
  const QTextCursor c = contentEditor_->textCursor();
  if (contentEditor_->document()->isEmpty()) return runOf(contentEditor_->currentCharFormat());
  QTextCursor at(contentEditor_->document());
  // The character after the selection's start (or the one before the cursor, which typing
  // continues).
  at.setPosition(c.hasSelection() ? c.selectionStart() + 1 : std::max(1, c.position()));
  return runOf(at.charFormat());
}

void DocumentView::restyleContentEdit(const TextStyleChange& change) {
  if (!contentEditor_) return;
  QTextDocument* doc = contentEditor_->document();
  const double ppp = pagePixelsPerPoint(editing_.page), dpi = logicalDpiY();
  if (change.align) {
    editing_.align = *change.align;
    // Lined up anywhere but the left needs a box to line up in: as wide as the text is now.
    if (editing_.align != pdfz::TextAlign::Left && editing_.width <= 0) {
      editing_.width = std::max(editing_.style.size, contentEditor_->textWidth() / ppp);
      contentEditor_->setAutoWidth(false);
    }
  }
  TextStyleChange chars = change;
  chars.align.reset();
  QTextCursor c = contentEditor_->textCursor();
  if (!chars.empty()) {
    if (c.hasSelection()) {
      restyleSelection(c, chars, ppp, dpi);
    } else {
      // All of it, sizes in proportion: the spacing too.
      const double from = editing_.style.size;
      applyStyle(editing_.style, chars);
      if (chars.size && from > 0) editing_.lineSpacing *= *chars.size / from;
      QTextCursor all(doc);
      all.select(QTextCursor::Document);
      RichText text = richFromDocument(doc);
      for (RichRun& r : text) applyStyle(r, chars, from);
      if (!text.empty()) {
        const int pos = c.position();
        fillDocument(doc, text, ppp, dpi);
        QTextCursor back(doc);
        back.setPosition(std::min(pos, doc->characterCount() - 1));
        contentEditor_->setTextCursor(back);
      }
      contentEditor_->setCurrentCharFormat(charFormat(editing_.style, ppp, dpi));
    }
  }
  layoutContentEditor(true);
  fitContentEditor();
  emit contentEditStyleChanged();
}

// The editor's text sits where the page's did: its first baseline on the block's.
void DocumentView::layoutContentEditor(bool restyle) {
  if (!contentEditor_) return;
  const int page = editing_.page;
  if (page < 0 || page >= int(pageRects_.size())) {
    contentEditor_->hide();
    return;
  }
  const double ppp = pagePixelsPerPoint(page);
  const double pad = 2;  // pixels
  const RichRun first = [&] {
    // The first line's ascent: its first character's font.
    QTextCursor at(contentEditor_->document());
    if (contentEditor_->document()->isEmpty()) return editing_.style;
    at.setPosition(1);
    return runOf(at.charFormat());
  }();
  const double ascent = QFontMetricsF(qtFont(first.font, 1000)).ascent() / 1000 * first.size;
  const double lines = std::max(1, int(contentEditor_->document()->blockCount()));
  const double top = editing_.origin.y - ascent - pad / ppp;
  const double scale = editing_.width > 0 ? editorTextScale() : 1;
  const double width = editing_.width > 0 ? editing_.width * std::max(1.0, scale) + 2 * pad / ppp
                                          : std::max(editing_.style.size * 2, contentEditor_->textWidth() / ppp + editing_.style.size * 0.8 + 2 * pad / ppp);
  const double height = std::max(editing_.lineSpacing * lines, contentEditor_->contentHeight() / ppp);
  const QRectF r = toViewport(page, pdfz::RectF{editing_.origin.x - pad / ppp, top, editing_.origin.x - pad / ppp + width,
                                                top + height + 2 * pad / ppp});
  contentEditor_->setGeometry(QRect(QPoint(int(std::floor(r.left())), int(std::floor(r.top()))),
                                    QPoint(int(std::ceil(r.right())), int(std::ceil(r.bottom())))));
  // Its lines break where the page's will.
  contentEditor_->setWrapWidth(editing_.width > 0 ? editing_.width * ppp * scale : 0);
  if (!restyle) return;
  QFont font = qtFont(editing_.style.font, 10);
  font.setPointSizeF(std::max(0.5, editing_.style.size * ppp * 72.0 / logicalDpiY()));
  contentEditor_->setLook(font, editing_.style.color, 0, pad);
  rescaleDocument(contentEditor_->document(), ppp, logicalDpiY());
  setDocumentAlignment(contentEditor_->document(), editing_.align);
  // Tab stops: the paragraphs' own (which the layout takes over the document's), then every
  // half inch.
  QTextOption opt = contentEditor_->document()->defaultTextOption();
  opt.setUseDesignMetrics(true);  // laid out as on the page, not to the screen's pixels
  setTabStops(opt, editing_.tabs, ppp);
  contentEditor_->document()->setDefaultTextOption(opt);
  QTextCursor all(contentEditor_->document());
  all.select(QTextCursor::Document);
  QTextBlockFormat bf;
  bf.setTabPositions(opt.tabs());
  all.mergeBlockFormat(bf);
  // Lines a fixed distance apart, as on the page; at least that, if some text is larger.
  double largest = 0;
  for (const RichRun& run : richFromDocument(contentEditor_->document())) largest = std::max(largest, run.size);
  contentEditor_->setLineHeight(editing_.lineSpacing * ppp, largest > editing_.style.size * 1.05);
}

void DocumentView::fitContentEditor() {
  layoutContentEditor(false);
  viewport()->update();  // its frame
}

double DocumentView::editorTextScale() const {
  if (editing_.page < 0) return 1;
  const double ppp = pagePixelsPerPoint(editing_.page);
  const QString sample = QStringLiteral("The quick brown fox jumps over the lazy dog, 0123456789 TIMES.");
  const QFont screen = charFormat(editing_.style, ppp, logicalDpiY()).font();
  const double exact = QFontMetricsF(qtFont(editing_.style.font, 1000)).horizontalAdvance(sample) / 1000 * editing_.style.size * ppp;
  if (exact <= 0) return 1;
  return std::clamp(QFontMetricsF(screen).horizontalAdvance(sample) / exact, 0.8, 1.25);
}

std::array<QPointF, 2> DocumentView::editorHandles() const {
  const QRectF r = QRectF(contentEditor_->geometry()).adjusted(-2, -2, 2, 2);
  return {QPointF(r.left(), r.center().y()), QPointF(r.right(), r.center().y())};
}

int DocumentView::editorHandleUnder(QPointF viewportPos) const {
  if (!contentEditor_ || !contentEditor_->isVisible()) return -1;
  const auto h = editorHandles();
  for (int i = 0; i < 2; ++i)
    if (std::abs(viewportPos.x() - h[std::size_t(i)].x()) <= 6 && std::abs(viewportPos.y() - h[std::size_t(i)].y()) <= 6) return i;
  return -1;
}

bool DocumentView::visibleCenter(int& page, pdfz::PointF& point) const {
  if (pageRects_.empty()) return false;
  page = currentPage_;
  const QPointF c = pointOnPage(page, QPointF(viewport()->width() / 2.0, viewport()->height() / 2.0));
  const pdfz::SizeF s = renderer_->document()->pageSize(page);
  point = {std::clamp(c.x(), 0.0, s.width), std::clamp(c.y(), 0.0, s.height)};
  return true;
}

void DocumentView::paintContent(QPainter& p) {
  const QColor accent = palette().color(QPalette::Highlight);
  const QRectF vis = visibleRect();
  const int first = pageAt(vis.top()), last = pageAt(vis.bottom());
  p.setBrush(Qt::NoBrush);
  auto selected = [&](int page, const pdfz::ContentBlock& b) {
    return page == contentPage_ && std::any_of(contentSel_.begin(), contentSel_.end(),
                                               [&](const pdfz::ContentBlock& s) { return s.objects == b.objects; });
  };
  // Text and pictures in dotted boxes; shapes only when the mouse is over one.
  for (int i = first; i <= last && i >= 0; ++i) {
    p.setPen(QPen(QColor(0x60, 0x60, 0x60, 150), 1, Qt::DotLine));
    for (const pdfz::ContentBlock& b : *content_->get(i))
      if (b.kind != pdfz::ContentBlock::Kind::Graphic && !selected(i, b))
        p.drawRect(toViewport(i, b.rect).adjusted(-1.5, -1.5, 1.5, 1.5));
  }
  if (hoverContentPage_ >= 0 && hoverContentPage_ < int(pageRects_.size()) && drag_ == Drag::None) {
    p.setPen(QPen(accent, 1, Qt::DotLine));
    p.drawRect(toViewport(hoverContentPage_, hoverContentRect_).adjusted(-1.5, -1.5, 1.5, 1.5));
  }
  if (drag_ == Drag::MarqueeContent && dragMoved_) {
    QColor fill = accent;
    fill.setAlpha(40);
    p.setPen(QPen(accent, 1));
    p.setBrush(fill);
    p.drawRect(toViewport(dragPage_, pdfz::RectF{dragStart_.x(), dragStart_.y(), dragNow_.x(), dragNow_.y()}.normalized()));
    p.setBrush(Qt::NoBrush);
  }
  if (contentPage_ >= 0 && contentPage_ < int(pageRects_.size())) {
    // Each selected block, and (for more than one) the box round them all.
    p.setPen(QPen(accent, 1, Qt::DashLine));
    if (contentSel_.size() > 1)
      for (const pdfz::ContentBlock& b : contentSel_) p.drawRect(toViewport(contentPage_, b.rect).adjusted(-1, -1, 1, 1));
    const bool dragging = (drag_ == Drag::MoveContent || drag_ == Drag::ResizeContent || drag_ == Drag::RotateContent) && dragMoved_;
    const pdfz::RectF sel = contentSelectionRect();
    // A little outside the content, in page points.
    const double out = 1.5 / pagePixelsPerPoint(contentPage_);
    const pdfz::RectF framed{sel.left - out, sel.top - out, sel.right + out, sel.bottom + out};
    if (dragging) {  // where it's going: the frame moved, stretched or turned
      p.setPen(QPen(accent, 1.5));
      p.drawPolygon(contentOutline(contentPage_, framed, contentDragAffine()));
      p.setPen(QPen(accent, 1, Qt::DotLine));
    } else {
      p.setPen(QPen(accent, 1.5));
    }
    const QRectF r = toViewport(contentPage_, framed);
    p.drawRect(r);
    if (contentHandlesShown() && !dragging) {
      const auto pts = handlePoints(r);
      p.setPen(QPen(accent, 1));
      p.drawLine(pts[1], pts[8]);
      p.setBrush(Qt::white);
      for (int i = 0; i < 8; ++i) p.drawRect(QRectF(pts[std::size_t(i)].x() - 3.5, pts[std::size_t(i)].y() - 3.5, 7, 7));
      p.setBrush(accent);
      p.drawEllipse(pts[8], 4.5, 4.5);
      p.setBrush(Qt::NoBrush);
    }
  }
  if (contentEditor_) {
    p.setPen(QPen(accent, 1, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRectF(contentEditor_->geometry()).adjusted(-2, -2, 2, 2));
    // Its sides' handles: dragged, the box gets wider or narrower.
    p.setPen(QPen(accent, 1));
    p.setBrush(Qt::white);
    for (const QPointF& h : editorHandles()) p.drawRect(QRectF(h.x() - 3.5, h.y() - 3.5, 7, 7));
    p.setBrush(Qt::NoBrush);
  }
}

// ---------------------------------------------------------------------------------------------
// Form fields

void DocumentView::setHighlightFields(bool on) {
  highlightFields_ = on;
  viewport()->update();
}

void DocumentView::setPresenting(bool on) {
  setVerticalScrollBarPolicy(on ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAlwaysOn);
  setHorizontalScrollBarPolicy(on ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
}

QCursor DocumentView::crossCursor() const { return crosshairCursor(devicePixelRatioF()); }

bool DocumentView::viewportEvent(QEvent* e) {
  // The preview of what's being placed goes when the mouse leaves the pages.
  if (e->type() == QEvent::Leave && hoverPage_ >= 0) {
    hoverPage_ = -1;
    viewport()->update();
  }
  return QAbstractScrollArea::viewportEvent(e);
}

void DocumentView::setCommentTips(bool on) {
  commentTips_ = on;
  if (!on) QToolTip::hideText();
}

void DocumentView::fieldsChanged() {
  if (focusPage_ >= 0 && !focusedField()) focusPage_ = focusIndex_ = -1;
  viewport()->update();
}

bool DocumentView::fieldUnder(QPointF vp, int& page, int& listPos) const {
  if (!fields_->hasForm()) return false;
  QPointF pt;
  if (!pagePointAt(vp, page, pt, false)) return false;
  listPos = fieldAt(*fields_->get(page), pt.x(), pt.y());
  return listPos >= 0;
}

bool DocumentView::linkUnder(QPointF vp, int& page, int& listPos) const {
  page = listPos = -1;
  if (tool_ != Tool::Select && tool_ != Tool::Hand) return false;
  QPointF pt;
  if (!pagePointAt(vp, page, pt, false)) return false;
  listPos = ::linkAt(*links_->get(page), pt.x(), pt.y());
  if (listPos < 0) return false;
  // What's over it gets the click instead.
  int otherPage, otherPos;
  if (tool_ == Tool::Select && (annotationUnder(vp, otherPage, otherPos) || fieldUnder(vp, otherPage, otherPos))) return false;
  return true;
}

bool DocumentView::linkAt(QPoint viewportPos, pdfz::Document::Link& link) const {
  int page, listPos;
  if (!linkUnder(viewportPos, page, listPos)) return false;
  link = (*links_->get(page))[std::size_t(listPos)];
  return true;
}

const pdfz::FormField* DocumentView::focusedField() const {
  if (focusPage_ < 0) return nullptr;
  const auto list = fields_->get(focusPage_);
  for (const pdfz::FormField& f : *list)
    if (f.index == focusIndex_) return &f;  // the cache keeps the list alive
  return nullptr;
}

void DocumentView::setFieldFocus(int page, int index) {
  if (focusPage_ == page && focusIndex_ == index) return;
  focusPage_ = page;
  focusIndex_ = index;
  viewport()->update();
}

void DocumentView::activateField(int page, const pdfz::FormField& f) {
  setFieldFocus(page, f.index);
  if (f.readOnly) return;
  using T = pdfz::FieldType;
  switch (f.type) {
    case T::Text: startFieldEdit(page, f); break;
    case T::CheckBox: emit fieldCheckRequested(page, f.index, !f.checked); break;
    case T::RadioButton:
      if (!f.checked) emit fieldCheckRequested(page, f.index, true);
      break;
    case T::ComboBox:
    case T::ListBox: showChoices(page, f); break;
    case T::Signature: emit signatureFieldClicked(page, f.rect); break;
    default: break;
  }
}

void DocumentView::showChoices(int page, const pdfz::FormField& f) {
  QMenu menu(this);
  for (std::size_t i = 0; i < f.options.size(); ++i) {
    QAction* a = menu.addAction(QString::fromStdString(f.options[i]));
    a->setCheckable(true);
    a->setChecked(i < f.selected.size() && f.selected[i]);
    a->setData(int(i));
  }
  QAction* other = nullptr;
  if (f.editable) {  // a combo box that takes any text
    if (!f.options.empty()) menu.addSeparator();
    other = menu.addAction(tr("Type Something Else…"));
  }
  const QRectF r = toViewport(page, f.rect);
  menu.setMinimumWidth(int(r.width()));
  QAction* picked = menu.exec(viewport()->mapToGlobal(r.bottomLeft().toPoint()));
  if (!picked) return;
  if (picked == other) {
    startFieldEdit(page, f);
    return;
  }
  const int option = picked->data().toInt();
  if (option >= 0 && !(std::size_t(option) < f.selected.size() && f.selected[std::size_t(option)] && !f.multiSelect))
    emit fieldChoiceRequested(page, f.index, option);
}

void DocumentView::startFieldEdit(int page, const pdfz::FormField& f) {
  commitTextEdit();
  commitFieldEdit();
  if (page < 0 || page >= int(pageRects_.size())) return;
  fieldPage_ = page;
  fieldEdited_ = f;
  setFieldFocus(page, f.index);
  const quint64 gen = ++fieldGeneration_;
  auto onFinished = [this, gen] {
    if (gen == fieldGeneration_) commitFieldEdit();
  };
  auto onTab = [this, gen](bool back) {
    if (gen != fieldGeneration_) return;
    commitFieldEdit();
    moveFieldFocus(back);
  };
  const QString value = QString::fromStdString(f.value);
  if (f.multiline) {
    auto* ed = new InlineTextEdit(viewport());
    ed->setFormField(Qt::white);
    ed->setPlainText(value);
    connect(ed, &InlineTextEdit::finished, this, onFinished, Qt::QueuedConnection);
    connect(ed, &InlineTextEdit::tabbed, this, onTab);
    fieldEditor_ = ed;
  } else {
    auto* ed = new FieldLineEdit(viewport());
    ed->setText(value);
    if (f.maxLength > 0) ed->setMaxLength(f.maxLength);
    if (f.password) ed->setEchoMode(QLineEdit::Password);
    connect(ed, &FieldLineEdit::finished, this, onFinished, Qt::QueuedConnection);
    connect(ed, &FieldLineEdit::tabbed, this, onTab);
    fieldEditor_ = ed;
  }
  layoutFieldEditor(true);
  ensureVisible(page, f.rect);
  fieldEditor_->show();
  fieldEditor_->setFocus(Qt::OtherFocusReason);
  if (auto* line = qobject_cast<FieldLineEdit*>(fieldEditor_)) line->selectAll();  // typing replaces
  else static_cast<InlineTextEdit*>(fieldEditor_)->moveCursor(QTextCursor::End);
  viewport()->update();
}

void DocumentView::commitFieldEdit() {
  if (!fieldEditor_) return;
  QWidget* ed = fieldEditor_;
  fieldEditor_ = nullptr;
  ++fieldGeneration_;
  QString text;
  if (auto* line = qobject_cast<FieldLineEdit*>(ed)) text = line->text();
  else text = static_cast<InlineTextEdit*>(ed)->toPlainText();
  if (ed->hasFocus()) setFocus();
  ed->hide();
  ed->deleteLater();
  const int page = fieldPage_;
  fieldPage_ = -1;
  viewport()->update();
  if (text != QString::fromStdString(fieldEdited_.value)) emit fieldTextChanged(page, fieldEdited_.index, text);
}

void DocumentView::layoutFieldEditor(bool restyle) {
  if (!fieldEditor_) return;
  if (fieldPage_ < 0 || fieldPage_ >= int(pageRects_.size())) {
    fieldEditor_->hide();
    return;
  }
  const QRectF r = toViewport(fieldPage_, fieldEdited_.rect);
  fieldEditor_->setGeometry(QRect(QPoint(int(std::floor(r.left())), int(std::floor(r.top()))),
                                  QPoint(int(std::ceil(r.right())) - 1, int(std::ceil(r.bottom())) - 1)));
  if (!restyle) return;
  const pdfz::FormField& f = fieldEdited_;
  const double ppp = pagePixelsPerPoint(fieldPage_);
  // "Auto" size: what fits the field's height (a multi-line field: a usual size).
  const double size = f.fontSize > 0 ? f.fontSize : f.multiline ? 10 : std::clamp(f.rect.height() * 0.62, 6.0, 14.0);
  QFont font = fontFor("Helv", 10);
  font.setPointSizeF(std::max(0.5, size * ppp * 72.0 / logicalDpiY()));
  const QColor color = toQColor(f.textColor);
  if (auto* line = qobject_cast<FieldLineEdit*>(fieldEditor_)) {
    line->setFont(font);
    QPalette pal = line->palette();
    pal.setColor(QPalette::Base, Qt::white);
    pal.setColor(QPalette::Text, color);
    line->setPalette(pal);
    line->setAlignment((f.alignment == 1 ? Qt::AlignHCenter : f.alignment == 2 ? Qt::AlignRight : Qt::AlignLeft) |
                       Qt::AlignVCenter);
    const int pad = int(std::lround(2 * ppp));
    line->setTextMargins(pad, 0, pad, 0);
  } else {
    static_cast<InlineTextEdit*>(fieldEditor_)->setLook(font, color, f.alignment, 2 * ppp);
  }
}

// Tab order: the fields in the order of the page's widgets, page after page, around the end.
void DocumentView::moveFieldFocus(bool backwards) {
  const int pages = int(pageRects_.size());
  if (!fields_->hasForm() || pages == 0) return;
  int page = focusPage_ >= 0 ? focusPage_ : currentPage_;
  int from = focusPage_ >= 0 ? focusIndex_ : (backwards ? INT_MAX : -1);
  for (int step = 0; step <= pages; ++step) {
    const auto list = fields_->get(page);
    const pdfz::FormField* best = nullptr;
    for (const pdfz::FormField& f : *list) {
      if (!isFillable(f) || f.readOnly) continue;
      if (backwards ? (f.index < from && (!best || f.index > best->index))
                    : (f.index > from && (!best || f.index < best->index)))
        best = &f;
    }
    if (best) {
      const pdfz::FormField f = *best;
      setFieldFocus(page, f.index);
      ensureVisible(page, f.rect);
      if (f.type == pdfz::FieldType::Text) startFieldEdit(page, f);
      return;
    }
    page = backwards ? (page - 1 + pages) % pages : (page + 1) % pages;
    from = backwards ? INT_MAX : -1;
  }
}

bool DocumentView::focusNextPrevChild(bool next) {
  // Tab goes from field to field while the pages have the keyboard.
  if (fields_->hasForm() && tool_ == Tool::Select && hasFocus()) {
    moveFieldFocus(!next);
    return true;
  }
  return QAbstractScrollArea::focusNextPrevChild(next);
}

bool DocumentView::pagePointAt(QPointF vp, int& page, QPointF& point, bool clamp) const {
  if (pageRects_.empty()) return false;
  const QPointF c = vp + visibleRect().topLeft();
  page = pageAt(c.y());
  const QRectF& r = pageRects_[std::size_t(page)];
  if (!clamp && !r.contains(c)) return false;
  const double ppp = pageRects_[std::size_t(page)].width() / std::max(1e-9, renderer_->document()->pageSize(page).width);
  point = (c - r.topLeft()) / ppp;
  return true;
}

QRectF DocumentView::toViewport(int page, const pdfz::RectF& r) const {
  const QRectF& pr = pageRects_[std::size_t(page)];
  const double ppp = pr.width() / std::max(1e-9, renderer_->document()->pageSize(page).width);
  return QRectF(pr.left() + r.left * ppp, pr.top() + r.top * ppp, r.width() * ppp, r.height() * ppp)
      .translated(-visibleRect().topLeft());
}

bool DocumentView::overText(QPointF vp) const {
  int page;
  QPointF pt;
  if (!pagePointAt(vp, page, pt, false)) return false;
  const auto text = text_->get(page);
  return text && text->charAt(pt.x(), pt.y(), 1.5) >= 0;
}

void DocumentView::extendSelectionTo(QPointF vp) {
  int page;
  QPointF pt;
  if (!pagePointAt(vp, page, pt, true)) return;
  const auto text = text_->get(page);
  int caret = 0;
  if (text && !text->empty()) {
    const QRectF& r = pageRects_[std::size_t(page)];
    const double contentY = vp.y() + visibleRect().top();
    if (contentY > r.bottom()) caret = text->size();  // in the gap below the page
    else if (contentY < r.top()) caret = 0;
    else caret = std::max(0, text->caretAt(pt.x(), pt.y()));
  }
  setSelection(anchor_, {page, caret});
}

void DocumentView::setSelection(TextPos anchor, TextPos focus) {
  const bool had = hasSelection();
  if (anchor == anchor_ && focus == focus_) return;
  anchor_ = anchor;
  focus_ = focus;
  viewport()->update();
  if (had != hasSelection() || hasSelection()) emit selectionChanged(hasSelection());
}

bool DocumentView::hasSelection() const { return !(anchor_ == focus_); }

void DocumentView::clearSelection() {
  selecting_ = false;
  setSelection({}, {});
}

std::pair<int, int> DocumentView::selectionOn(int page) const {
  if (!hasSelection()) return {0, 0};
  const TextPos a = std::min(anchor_, focus_);
  const TextPos b = std::max(anchor_, focus_);
  if (page < a.page || page > b.page) return {0, 0};
  return {page == a.page ? a.caret : 0, page == b.page ? b.caret : INT_MAX};
}

QString DocumentView::selectedText() const {
  if (!hasSelection()) return {};
  const TextPos a = std::min(anchor_, focus_);
  const TextPos b = std::max(anchor_, focus_);
  QString out;
  for (int p = a.page; p <= b.page; ++p) {
    const auto text = text_->get(p);
    if (!text) continue;
    const auto [s0, s1] = selectionOn(p);
    if (p > a.page && !out.isEmpty() && !out.endsWith('\n')) out += '\n';
    out += QString::fromStdString(text->textUtf8(s0, s1));
  }
  return out;
}

void DocumentView::selectAll() {
  if (pageRects_.empty()) return;
  setSelection({0, 0}, {int(pageRects_.size()) - 1, INT_MAX});
}

void DocumentView::selectRange(int page, int start, int end) {
  if (page < 0 || page >= int(pageRects_.size())) return;
  setSelection({page, start}, {page, end});
  const auto text = text_->get(page);
  if (!text) return;
  pdfz::RectF all;
  for (const pdfz::RectF& r : text->selectionRects(start, end)) all = all.united(r);
  if (!all.empty()) ensureVisible(page, all);
}

void DocumentView::ensureVisible(int page, const pdfz::RectF& rect) {
  if (page < 0 || page >= int(pageRects_.size())) return;
  const QRectF r = toViewport(page, rect);  // viewport coordinates
  const QRectF vp = QRectF(viewport()->rect()).adjusted(20, 20, -20, -20);
  if (r.top() < vp.top() || r.bottom() > vp.bottom())
    verticalScrollBar()->setValue(verticalScrollBar()->value() + int(r.center().y() - viewport()->height() / 2.0));
  if (r.left() < vp.left() || r.right() > vp.right())
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() + int(r.center().x() - viewport()->width() / 2.0));
  viewport()->update();
}

void DocumentView::searchChanged() { viewport()->update(); }

void DocumentView::changeEvent(QEvent* e) {
  QAbstractScrollArea::changeEvent(e);
  if (e->type() == QEvent::PaletteChange || e->type() == QEvent::StyleChange) viewport()->update();
}
