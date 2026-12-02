// SPDX-License-Identifier: GPL-3.0-only
// A PDF document: open, inspect, render, rearrange pages, save. A thin, thread-safe layer over
// PDFium with no Qt in it, so it can be tested on its own and used by command-line tools.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <shared_mutex>
#include <string>
#include <vector>

#include "core/geometry.hpp"

namespace pdfz {

// Sizes and positions on a page are in PDF points (1/72 inch), as the page is displayed: a
// page with /Rotate 90 reports its width and height swapped.
struct SizeF {
  double width = 0;
  double height = 0;
  friend bool operator==(const SizeF&, const SizeF&) = default;
};

// Letter and A4, the sizes a new blank page usually wants.
inline constexpr SizeF kLetter{612, 792};
inline constexpr SizeF kA4{595.276, 841.89};

// A rendered region: 32-bit pixels, rows top to bottom, bytes B,G,R,A (alpha always 255; the
// page background is painted white). On little-endian machines this is QImage::Format_RGB32.
struct Bitmap {
  int width = 0;
  int height = 0;
  int stride = 0;  // bytes per row
  std::vector<std::uint8_t> pixels;

  bool empty() const { return width <= 0 || height <= 0; }
  // The pixel at (x, y) as 0xAARRGGBB.
  std::uint32_t pixel(int x, int y) const;
};

// A rectangle in device pixels of a page rendered at some scale; (0, 0) is the page's top-left.
struct PixelRect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

enum RenderFlag : unsigned {
  RenderAnnotations = 1u << 0,  // draw annotations and form fields (what a viewer wants)
  RenderForPrinting = 1u << 1,  // annotation print/no-print flags, print-quality images
  RenderGrayscale = 1u << 2,
};

enum class OpenError {
  None,
  File,      // missing or unreadable
  Format,    // not a PDF, or too damaged to open
  Password,  // needs a password, or the one given is wrong
  Security,  // encrypted in a way PDFium doesn't support
  Unknown,
};

const char* describe(OpenError e);

class Document;
struct PageText;
struct PageFrame;
struct Annotation;
struct FormField;
struct StampDrawing;
struct ContentBlock;
struct TextLines;
struct PlacedText;
struct Affine;
struct PageShape;
enum class Arrange;

// The complete bytes of a PDF file, shared without copying (an open document keeps its file's
// bytes; undo snapshots are these too).
using Bytes = std::shared_ptr<const std::vector<std::uint8_t>>;

namespace detail {
// A thin outline with mitered corners (as AutoCAD's shapes have: triangles, filled and
// outlined with a zero-width line): the path (FPDF_PAGEOBJECT, on the page or in one of its
// forms), its width in points, and where it is (the bounds of the page object it's in, in user
// space). See Document::render().
struct ThinMiter {
  void* path = nullptr;
  double width = 0;
  float left = 0, bottom = 0, right = 0, top = 0;
};
}  // namespace detail

struct OpenResult {
  std::unique_ptr<Document> document;
  OpenError error = OpenError::None;
};

class Document {
public:
  // Reads the whole file into memory and opens it from there, so the file itself isn't held
  // open (on Windows an open file can't be replaced, and "Save" writes over the original).
  static OpenResult open(const std::filesystem::path& path, const std::string& password = {});
  static OpenResult openMemory(std::vector<std::uint8_t> bytes, const std::string& password = {});
  static OpenResult openBytes(Bytes bytes, const std::string& password = {});
  // A new document with no pages.
  static std::unique_ptr<Document> create();

  ~Document();
  Document(const Document&) = delete;
  Document& operator=(const Document&) = delete;

  int pageCount() const;
  // Displayed size of a page (see SizeF), from a cache: cheap, no PDFium call.
  SizeF pageSize(int index) const;
  // The /Rotate of a page: 0, 90, 180 or 270.
  int pageRotation(int index) const;
  // Info dictionary entries ("Title", "Author", ...), empty if missing.
  std::string metadata(const std::string& key) const;
  // The PDF version, e.g. 17 for 1.7; 0 for a document made with create().
  int fileVersion() const;

  // Renders part of a page at `scale` device pixels per point. `region` is in the pixels of
  // the whole page at that scale; a region of {0, 0, ceil(w*scale), ceil(h*scale)} is the
  // whole page. Returns an empty Bitmap if the page can't be loaded.
  //
  // Where PDFium draws a page poorly below its detail, it's drawn two or three times as large
  // and scaled down: a scan (PDFium shrinks pictures by skipping pixels: jagged, blotchy text),
  // or a logo made of many small shapes, each filled and outlined with a hairline (as AutoCAD
  // writes them: PDFium's hairlines are a whole pixel, so they swell the shapes). Not when
  // printing.
  Bitmap render(int index, double scale, PixelRect region, unsigned flags = RenderAnnotations) const;
  // The whole page, scaled to fit inside maxWidth x maxHeight pixels.
  Bitmap renderFit(int index, int maxWidth, int maxHeight, unsigned flags = RenderAnnotations) const;

  // The text of a page with where each character is (see text.hpp). Empty for a page with no
  // text, or a scanned page without a text layer.
  PageText extractText(int index) const;

  // How the page's PDF coordinates map to the display frame.
  PageFrame pageFrame(int index) const;

  // Comments and markups (annotations.hpp). annotations() lists everything on the page except
  // links, form fields and the pop-ups that belong to notes.
  std::vector<Annotation> annotations(int page) const;
  // Adds `a` to the page and returns its index, or -1. The author, contents and dates are
  // written as given (modified and name are filled in when empty).
  int addAnnotation(int page, const Annotation& a);
  // Rewrites annotation `index` from `a`: geometry, colors, opacity, border, strings,
  // appearance. Returns its index afterwards (or -1): the same one, unless taking away a fill
  // meant making the annotation anew (PDFium can't remove a color entry), which puts it last.
  int updateAnnotation(int page, int index, const Annotation& a);
  // Moves an annotation by (dx, dy) display points, keeping its appearance.
  bool moveAnnotation(int page, int index, double dx, double dy);
  // Changes only the comment text, keeping the appearance (any kind, even ones pdfz didn't make).
  bool setAnnotationContents(int page, int index, const std::string& contents);
  // Removes an annotation, and its pop-up if it has one.
  bool removeAnnotation(int page, int index);
  // Hides or shows an annotation (its Hidden flag), e.g. while it's being edited in place.
  // Not an edit: snapshot() ignores it while the document is otherwise unedited.
  bool setAnnotationHidden(int page, int index, bool hidden);
  // A stamp (a signature, initials, a check mark...): `a` gives its rect, subject, author and
  // contents; `drawing` what it shows, scaled to the rect. Returns its index, or -1. Moving and
  // resizing it afterwards (moveAnnotation, updateAnnotation with a new rect) keeps the
  // drawing, scaled to fit.
  int addStamp(int page, const Annotation& a, const StampDrawing& drawing);
  // A stamp's drawing, read back from its appearance (to copy it): filled shapes and a
  // picture, in a box `width` x `height` (display points) that its rect is drawn in. False for
  // a stamp drawn otherwise (text, say, as other programs' stamps are).
  bool stampDrawing(int page, int index, StampDrawing& out) const;

  // Form fields (forms.hpp): the widgets on a page, and filling them in. The setters refuse
  // read-only fields. A field's value is shared by all its widgets (a radio group's buttons,
  // or a field shown on several pages).
  bool hasForm() const;
  std::vector<FormField> formFields(int page) const;
  bool setFieldText(int page, int index, const std::string& text);
  // A check box on or off; a radio button on (it turns its group's others off).
  bool setFieldChecked(int page, int index, bool checked);
  // Selects option `option` of a combo box or list box (for a multiple-selection list, only it).
  bool setFieldChoice(int page, int index, int option);

  // The page's own content (content.hpp): its text in blocks, and its pictures. The objects of
  // a block are page object indices, good until the page's content next changes.
  std::vector<ContentBlock> contentBlocks(int page) const;
  // Hides or shows objects while they're edited (not an edit, and not saved).
  bool setContentHidden(int page, const std::vector<int>& objects, bool hidden);
  bool moveContent(int page, const std::vector<int>& objects, double dx, double dy);  // display points
  // Scales objects (pictures) so what was in `from` fills `to` (display frame).
  bool resizeContent(int page, const std::vector<int>& objects, const RectF& from, const RectF& to);
  // Moves, scales, turns or flips objects by `m`, a map of the display frame.
  bool transformContent(int page, const std::vector<int>& objects, const Affine& m);
  bool deleteContent(int page, const std::vector<int>& objects);
  // Takes out `remove` (if any) and adds `text` in their place: editing a block's text, or
  // adding new text.
  bool replaceText(int page, const std::vector<int>& remove, const TextLines& text);
  bool replaceText(int page, const std::vector<int>& remove, const PlacedText& text);
  // Draw order: the objects moved up or down among the page's. Returns their indices after.
  std::vector<int> arrangeContent(int page, const std::vector<int>& objects, Arrange how);
  // Copying and pasting: the objects as a one-page PDF of their own, the page the same size as
  // theirs, the objects where they were on it. Pasting puts its objects on `page` in the same
  // place (from the top-left, as the pages are shown; on the page if they'd be off it), on top
  // of everything, and returns their indices. Empty on failure.
  Bytes copyContent(int page, const std::vector<int>& objects) const;
  std::vector<int> pasteContent(int page, const Bytes& copied);
  // The page's drawing as shapes (paths, and text as outlines), for a stamp or signature.
  // `pictures` (if given) is how many pictures there were, which aren't among the shapes.
  std::vector<PageShape> pageShapes(int page, int* pictures = nullptr) const;

  // Page editing. Indices are 0-based; each returns false (and changes nothing) on bad input.
  bool deletePage(int index);
  // Deletes several pages at once (distinct; not all of them).
  bool deletePages(std::vector<int> pages);
  // A blank page that becomes page `index` (index == pageCount() appends).
  bool insertBlankPage(int index, SizeF size);
  // A page that becomes page `index`, `size` points big, with a picture fitted in the middle
  // (inside `margin` points). The picture is JPEG data (kept as it is) or opaque BGRA pixels.
  struct PageImage {
    std::vector<std::uint8_t> jpeg;  // a whole JPEG file
    std::vector<std::uint8_t> bgra;  // or pixels, top row first
    int width = 0, height = 0;       // pixels, either way
  };
  bool insertImagePage(int index, SizeF size, const PageImage& image, double margin = 18);
  // A picture added to a page's content, filling `rect` (display frame).
  bool addContentImage(int page, const PageImage& image, const RectF& rect);
  // A drawing added to a page's content, filling `rect` (display frame): the first page of
  // `pdf` (a whole PDF file: an SVG drawn into one, say), as vector content of its own (a
  // form XObject), so it stays sharp and moves and resizes as one piece.
  bool addContentDrawing(int page, const std::vector<std::uint8_t>& pdf, const RectF& rect);
  // Copies `pages` of `source` (in that order) so they start at `index` here. `source` may not
  // be this document.
  bool importPages(const Document& source, const std::vector<int>& pages, int index);
  // Moves `pages` (distinct, any order) so that, in the order given, they start at `destIndex`
  // of the resulting document. Example: pages {4, 1} with destIndex 0 makes the old page 4
  // first and the old page 1 second.
  bool movePages(const std::vector<int>& pages, int destIndex);
  // Sets /Rotate (0, 90, 180 or 270, anything else rounds to those).
  bool setPageRotation(int index, int degrees);

  // A new document of just `pages` of this one, in that order (extracting, splitting). Made
  // from a copy of the whole file with the other pages taken out, so form fields, bookmarks'
  // targets on those pages and the document's settings come along. Null on bad input.
  std::unique_ptr<Document> extract(const std::vector<int>& pages) const;

  // Writes a complete new copy of the document. Saves to a temporary file next to `path` and
  // then replaces `path`, so a failed save never leaves a half-written file behind.
  bool save(const std::filesystem::path& path) const;
  std::vector<std::uint8_t> saveToMemory() const;
  // Saves a copy in which comments, signatures and filled-in form fields are part of the page
  // content: they can't be moved or changed any more. This document stays as it is.
  bool saveFlattened(const std::filesystem::path& path) const;
  // The document as it is now, as the bytes of a PDF: the bytes it was opened from while it is
  // unedited (no copy), otherwise a fresh save. Empty if saving fails.
  Bytes snapshot() const;
  // The password the document was opened with (needed to open its snapshots again).
  const std::string& password() const { return password_; }

  // True after any page edit, until the next successful save().
  bool modified() const { return modified_; }

  // Bookmarks (the document's outline), as a tree: each one's title, and the page it goes to
  // (-1 for none) and where on it (`top`, display points from the page's top; -1 for the top).
  struct Bookmark {
    std::string title;  // UTF-8
    int page = -1;
    double top = -1;
    std::vector<Bookmark> children;
  };
  std::vector<Bookmark> bookmarks() const;

  // What a click on a page can follow: its link annotations, and web and email addresses
  // written out in its text (as PDFium recognizes them), each with where it is on the page.
  // Links later in the list lie over earlier ones (the text's addresses come first). A link
  // over several lines is one entry per line. Links that run a script or a named command
  // aren't listed; hidden ones neither.
  struct Link {
    enum class Kind {
      Uri,   // an address (`uri`), as the file has it: not checked in any way
      GoTo,  // a place in this document (`page`, `top`)
      File,  // another file, to open or to run (`file`): listed so a click can say why not
    };
    Kind kind = Kind::Uri;
    RectF rect;             // display points
    std::string uri;        // UTF-8
    std::string file;       // UTF-8
    int page = -1;
    double top = -1;        // display points from the page's top; -1 for the top
    bool fromText = false;  // an address in the text, not a link annotation
  };
  std::vector<Link> links(int page) const;

  // Files attached to the document (its embedded files).
  struct Attachment {
    std::string name;         // the file name, UTF-8
    std::string description;  // UTF-8
    std::size_t size = 0;     // bytes
  };
  std::vector<Attachment> attachments() const;
  bool attachmentData(int index, std::vector<std::uint8_t>& out) const;
  // Attaches a file (an edit). False if one of that name is there already, or on failure.
  bool addAttachment(const std::string& name, const std::vector<std::uint8_t>& data);
  bool removeAttachment(int index);

  // Layers (optional content groups), by name, as the pages' content uses them (sorted). A
  // layer turned off isn't drawn (on screen, in thumbnails, or printed); this is a way of
  // looking at the document, not an edit, and isn't saved.
  std::vector<std::string> layers() const;
  void setLayerVisible(const std::string& name, bool visible);
  std::set<std::string> hiddenLayers() const;
  void setHiddenLayers(std::set<std::string> names);  // (carried over to an undo step's document)

  // The raw handle, for code that adds features on top of pdfz (annotations, forms). Lock
  // engineMutex() around every use of it.
  void* handle() const { return doc_; }

private:
  Document() = default;
  void refreshPageSizes();  // caller holds the engine lock
  bool writeTo(std::vector<std::uint8_t>& out) const;  // caller holds the engine lock

  void markEdited() {
    modified_ = true;
    edited_ = true;
    renderHints_.clear();
    layerNames_.reset();
  }
  // What a page holds that PDFium draws poorly at low resolution (see render()).
  struct RenderHints {
    double imageDensity = 0;  // the sharpest picture's pixels per point
    int hairlineFills = 0;    // shapes filled and outlined with a hairline
    std::vector<detail::ThinMiter> thinMiters;  // see render()
    // The objects in each layer (FPDF_PAGEOBJECT: on the page, or the forms on it).
    std::map<std::string, std::vector<void*>> layerObjects;
  };
  const RenderHints& renderHints(void* page) const;  // caller holds the engine lock
  // render(), at the scale given, as PDFium draws it.
  Bitmap renderAt(void* page, int index, double scale, PixelRect region, unsigned flags) const;
  // The caller holds the engine lock for all of these.
  // A parsed page, from a small cache: parsing a page's content is the slow part of anything
  // done with it (a detailed drawing can take a tenth of a second), so the pages in use stay
  // parsed. Owned by the cache; valid until the next call that changes the page list.
  void* cachedPage(int index) const;
  void dropCachedPages() const;
  void dropCachedPage(int index) const;
  // The page, ready for its content to be changed (content.cpp): its objects all in one
  // content stream. The handle may be another than cachedPage() gave before.
  void* pageForContentEdit(int index);
  // PDFium's form-fill environment, which form fields need to be drawn and filled in. Made
  // again after the page list changes, so it knows the fields of imported pages.
  void initForms();
  void exitForms();
  void closePage(void* page) const;
  // Has PDFium store appearances for the annotations changed since the last save.
  void flushAppearances() const;

  void* doc_ = nullptr;  // FPDF_DOCUMENT
  mutable std::vector<std::pair<std::string, void*>> fonts_;  // embedded fonts loaded, by key
  void* form_ = nullptr;  // FPDF_FORMHANDLE
  void* formInfo_ = nullptr;  // FPDF_FORMFILLINFO, which must outlive form_
  bool hasForm_ = false;
  Bytes bytes_;  // must outlive doc_: PDFium reads from it lazily
  std::string password_;
  bool edited_ = false;  // changed since it was opened (unlike modified_, saving doesn't reset it)
  mutable std::vector<std::pair<int, void*>> pages_;  // page index, FPDF_PAGE; most recent first
  mutable std::set<int> needsAppearances_;            // pages with changed annotations
  mutable std::map<void*, RenderHints> renderHints_;   // by FPDF_PAGE, while it's cached
  mutable std::optional<std::vector<std::string>> layerNames_;  // all pages' layers, once read
  std::set<std::string> hiddenLayers_;
  // Page sizes, read without the engine lock (the UI lays pages out while a worker renders).
  mutable std::shared_mutex sizesMutex_;
  std::vector<SizeF> sizes_;
  mutable bool modified_ = false;
};

}  // namespace pdfz
