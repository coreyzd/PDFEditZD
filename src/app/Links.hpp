// SPDX-License-Identifier: GPL-3.0-only
// Links in the app: the per-page cache of them, finding the one under the mouse, and following
// one that leaves the document: only to the web or to an email, and only once the user has
// said the site may be opened (the warning, or an answer remembered from it).
#pragma once

#include "core/document.hpp"

#include <QCache>
#include <QList>
#include <QString>
#include <QUrl>

#include <memory>
#include <utility>
#include <vector>

class QWidget;

using LinkList = std::vector<pdfz::Document::Link>;

class LinkCache {
public:
  void setDocument(std::shared_ptr<pdfz::Document> doc);
  std::shared_ptr<const LinkList> get(int page);  // empty for a page without links
  void invalidate() { cache_.clear(); }
  void invalidate(int page) { cache_.remove(page); }

private:
  std::shared_ptr<pdfz::Document> doc_;
  QCache<int, std::shared_ptr<const LinkList>> cache_{256};
};

// The link under a display point, topmost (last) first; -1 if none. Returns the position in
// `list`.
int linkAt(const LinkList& list, double x, double y);
// What hovering a link says: its address, or the page it goes to.
QString linkTip(const pdfz::Document::Link& link);

// An address from a link, looked at before anything is done with it.
struct LinkAddress {
  enum class Kind {
    Web,      // http or https, with a host
    Email,    // mailto
    Refused,  // anything else: a file, a program's own scheme, a script, something unreadable
  };
  Kind kind = Kind::Refused;
  QUrl url;      // what would be opened
  QString site;  // what the warning names: the host (in its plain ASCII form), or the email address
  QString key;   // what an answer is remembered under
};
LinkAddress linkAddress(const QString& uri);

// The sites the user has answered for with "remember" ticked (QSettings links/allowed and
// links/blocked), for all documents.
namespace SiteTrust {
enum class Answer { Ask, Allow, Block };
Answer answerFor(const QString& key);
void remember(const QString& key, Answer answer);  // Ask forgets it
QList<std::pair<QString, Answer>> all();           // sorted by site
}  // namespace SiteTrust

// The warning before a link is opened: Allow, Block or Cancel, and whether to remember the
// answer for the site.
enum class LinkChoice { Allow, Block, Cancel };
LinkChoice askAboutLink(QWidget* parent, const LinkAddress& address, bool& remember);

// Follows a web or email address from a document: opens it in the browser or the email
// program if the user allows it (asked now, or remembered), and never anything else. Returns
// what to say in the status bar (empty for nothing).
QString followAddress(QWidget* parent, const QString& uri);

// The list of remembered sites, where an answer can be taken back.
void showRememberedSites(QWidget* parent);
