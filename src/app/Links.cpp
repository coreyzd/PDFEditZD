// SPDX-License-Identifier: GPL-3.0-only
#include "Links.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStyle>
#include <QTreeWidget>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>

namespace {

QString tr(const char* text) { return QCoreApplication::translate("Links", text); }

const char kAllowed[] = "links/allowed";
const char kBlocked[] = "links/blocked";

// A long address cut in the middle, so both where it goes and how it ends can be seen.
QString shortened(const QString& text, int most = 90) {
  if (text.size() <= most) return text;
  const int head = most * 2 / 3, tail = most - head - 1;
  return text.left(head) + QChar(0x2026) + text.right(tail);
}

bool hasControlCharacters(const QString& s) {
  return std::any_of(s.begin(), s.end(), [](QChar c) { return c.unicode() < 0x20 || c.unicode() == 0x7F; });
}

}  // namespace

void LinkCache::setDocument(std::shared_ptr<pdfz::Document> doc) {
  doc_ = std::move(doc);
  cache_.clear();
}

std::shared_ptr<const LinkList> LinkCache::get(int page) {
  static const auto none = std::make_shared<const LinkList>();
  if (!doc_ || page < 0 || page >= doc_->pageCount()) return none;
  if (auto* hit = cache_.object(page)) return *hit;
  auto list = std::make_shared<const LinkList>(doc_->links(page));
  cache_.insert(page, new std::shared_ptr<const LinkList>(list));
  return list;
}

int linkAt(const LinkList& list, double x, double y) {
  for (int i = int(list.size()) - 1; i >= 0; --i) {
    const pdfz::RectF& r = list[std::size_t(i)].rect;
    if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return i;
  }
  return -1;
}

QString linkTip(const pdfz::Document::Link& link) {
  using Kind = pdfz::Document::Link::Kind;
  switch (link.kind) {
    case Kind::GoTo: return tr("Go to page %1").arg(link.page + 1);
    case Kind::File: return tr("Another file: %1").arg(shortened(QString::fromStdString(link.file)));
    case Kind::Uri: break;
  }
  return shortened(QString::fromStdString(link.uri), 110);
}

LinkAddress linkAddress(const QString& uri) {
  LinkAddress a;
  QString text = uri.trimmed();
  if (text.isEmpty() || text.size() > 4096 || hasControlCharacters(text)) return a;
  if (text.startsWith(QLatin1String("www."), Qt::CaseInsensitive)) text.prepend(QLatin1String("http://"));
  const QUrl url(text, QUrl::TolerantMode);
  if (!url.isValid()) return a;
  const QString scheme = url.scheme().toLower();
  if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
    // The host as the network will see it: letters from other alphabets that look like
    // Latin ones show up as "xn--...", not as the name they imitate.
    const QString host = QString::fromLatin1(QUrl::toAce(url.host())).toLower();
    if (host.isEmpty()) return a;
    a.kind = LinkAddress::Kind::Web;
    a.site = host;
    a.key = host;
  } else if (scheme == QLatin1String("mailto")) {
    const QString to = url.path(QUrl::FullyDecoded).trimmed();
    if (to.isEmpty() || !to.contains(QLatin1Char('@'))) return a;
    a.kind = LinkAddress::Kind::Email;
    a.site = to;
    a.key = QLatin1String("mailto:") + to.toLower();
    // Who it's to, and what it may start out saying: nothing else a link might ask of an
    // email program (attaching a file, say) is passed on.
    QUrlQuery kept;
    const auto items = QUrlQuery(url).queryItems(QUrl::FullyDecoded);
    for (const auto& [name, value] : items)
      if (QStringList{QStringLiteral("subject"), QStringLiteral("body"), QStringLiteral("cc"), QStringLiteral("bcc")}.contains(
              name.toLower()))
        kept.addQueryItem(name.toLower(), value);
    QUrl mail;
    mail.setScheme(QStringLiteral("mailto"));
    mail.setPath(to);
    mail.setQuery(kept);
    a.url = mail;
    return a;
  } else {
    return a;
  }
  a.url = url;
  return a;
}

namespace SiteTrust {

Answer answerFor(const QString& key) {
  const QSettings s;
  // Blocked wins, should a site ever be in both.
  if (s.value(kBlocked).toStringList().contains(key)) return Answer::Block;
  if (s.value(kAllowed).toStringList().contains(key)) return Answer::Allow;
  return Answer::Ask;
}

void remember(const QString& key, Answer answer) {
  if (key.isEmpty()) return;
  QSettings s;
  QStringList allowed = s.value(kAllowed).toStringList(), blocked = s.value(kBlocked).toStringList();
  allowed.removeAll(key);
  blocked.removeAll(key);
  if (answer == Answer::Allow) allowed << key;
  if (answer == Answer::Block) blocked << key;
  for (const auto& [name, list] : {std::pair{kAllowed, allowed}, std::pair{kBlocked, blocked}}) {
    if (list.isEmpty()) s.remove(QLatin1String(name));
    else s.setValue(QLatin1String(name), list);
  }
}

QList<std::pair<QString, Answer>> all() {
  const QSettings s;
  QList<std::pair<QString, Answer>> out;
  const QStringList blocked = s.value(kBlocked).toStringList();
  for (const QString& k : blocked) out.append({k, Answer::Block});
  for (const QString& k : s.value(kAllowed).toStringList())
    if (!blocked.contains(k)) out.append({k, Answer::Allow});
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  return out;
}

}  // namespace SiteTrust

LinkChoice askAboutLink(QWidget* parent, const LinkAddress& address, bool& remember) {
  const bool email = address.kind == LinkAddress::Kind::Email;
  QDialog dlg(parent);
  dlg.setWindowTitle(tr("Security Warning"));

  auto* icon = new QLabel(&dlg);
  const int iconSize = dlg.style()->pixelMetric(QStyle::PM_MessageBoxIconSize, nullptr, &dlg);
  icon->setPixmap(dlg.style()->standardIcon(QStyle::SP_MessageBoxWarning, nullptr, &dlg).pixmap(iconSize, iconSize));
  icon->setAlignment(Qt::AlignTop);

  // Everything from the document is shown as plain text.
  auto* lead = new QLabel(email ? tr("This document is trying to start an email to:") : tr("This document is trying to connect to:"), &dlg);
  auto* site = new QLabel(shortened(address.site), &dlg);
  site->setTextFormat(Qt::PlainText);
  site->setTextInteractionFlags(Qt::TextSelectableByMouse);
  QFont bold = site->font();
  bold.setBold(true);
  site->setFont(bold);
  auto* advice = new QLabel(email ? tr("If you trust this address, choose Allow. If you do not trust this address, choose Block.")
                                  : tr("If you trust this site, choose Allow. If you do not trust this site, choose Block."),
                            &dlg);
  advice->setWordWrap(true);
  auto* check = new QCheckBox(email ? tr("&Remember this action for this address for all PDF documents")
                                    : tr("&Remember this action for this site for all PDF documents"),
                              &dlg);
  check->setChecked(remember);

  auto* text = new QVBoxLayout;
  text->addWidget(lead);
  text->addWidget(site);
  if (!email) {
    // The whole address, since a site's name alone doesn't say where on it the link goes.
    const QString full = address.url.toString(QUrl::FullyEncoded);
    auto* whole = new QLabel(shortened(full), &dlg);
    whole->setTextFormat(Qt::PlainText);
    whole->setTextInteractionFlags(Qt::TextSelectableByMouse);
    whole->setToolTip(QStringLiteral("<span>%1</span>").arg(shortened(full, 1000).toHtmlEscaped()));
    QPalette pal = whole->palette();  // quieter than the site's name, still easy to read
    const QColor ink = pal.color(QPalette::WindowText), paper = pal.color(QPalette::Window);
    pal.setColor(QPalette::WindowText, QColor((ink.red() * 2 + paper.red()) / 3, (ink.green() * 2 + paper.green()) / 3,
                                              (ink.blue() * 2 + paper.blue()) / 3));
    whole->setPalette(pal);
    text->addWidget(whole);
  }
  text->addSpacing(8);
  text->addWidget(advice);
  text->addSpacing(8);
  text->addWidget(check);

  auto* top = new QHBoxLayout;
  top->addWidget(icon);
  top->addSpacing(8);
  top->addLayout(text, 1);

  auto* buttons = new QDialogButtonBox(&dlg);
  QPushButton* allow = buttons->addButton(tr("&Allow"), QDialogButtonBox::AcceptRole);
  QPushButton* block = buttons->addButton(tr("&Block"), QDialogButtonBox::DestructiveRole);
  buttons->addButton(QDialogButtonBox::Cancel);
  allow->setDefault(true);

  auto* all = new QVBoxLayout(&dlg);
  all->addLayout(top);
  all->addSpacing(8);
  all->addWidget(buttons);
  all->setSizeConstraint(QLayout::SetFixedSize);

  LinkChoice choice = LinkChoice::Cancel;
  QObject::connect(allow, &QPushButton::clicked, &dlg, [&] {
    choice = LinkChoice::Allow;
    dlg.accept();
  });
  QObject::connect(block, &QPushButton::clicked, &dlg, [&] {
    choice = LinkChoice::Block;
    dlg.accept();
  });
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  dlg.exec();
  remember = choice != LinkChoice::Cancel && check->isChecked();
  return choice;
}

QString followAddress(QWidget* parent, const QString& uri) {
  const LinkAddress address = linkAddress(uri);
  if (address.kind == LinkAddress::Kind::Refused) {
    QMessageBox box(QMessageBox::Warning, tr("Link Not Opened"),
                    tr("PDFEditZD only opens links to web pages (http, https) and email addresses. This link goes somewhere "
                       "else, so it wasn't opened:"),
                    QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(shortened(uri, 300));
    box.exec();
    return {};
  }
  using SiteTrust::Answer;
  Answer answer = SiteTrust::answerFor(address.key);
  if (answer == Answer::Ask) {
    bool remember = false;
    const LinkChoice choice = askAboutLink(parent, address, remember);
    if (choice == LinkChoice::Cancel) return {};
    answer = choice == LinkChoice::Allow ? Answer::Allow : Answer::Block;
    if (remember) SiteTrust::remember(address.key, answer);
    if (answer == Answer::Block) return remember ? tr("Links to %1 will stay blocked.").arg(address.site) : QString();
  } else if (answer == Answer::Block) {
    return tr("Links to %1 are blocked (Edit > Allowed and Blocked Sites).").arg(address.site);
  }
  if (!QDesktopServices::openUrl(address.url)) return tr("The link to %1 couldn't be opened.").arg(address.site);
  return address.kind == LinkAddress::Kind::Email ? tr("Started an email to %1").arg(address.site) : tr("Opened %1").arg(address.site);
}

void showRememberedSites(QWidget* parent) {
  QDialog dlg(parent);
  dlg.setWindowTitle(tr("Allowed and Blocked Sites"));
  auto* note = new QLabel(tr("Links to these sites and email addresses are opened, or blocked, without asking. Remove one to be "
                             "asked again the next time a document links to it."),
                          &dlg);
  note->setWordWrap(true);
  auto* list = new QTreeWidget(&dlg);
  list->setRootIsDecorated(false);
  list->setSelectionMode(QAbstractItemView::ExtendedSelection);
  list->setHeaderLabels({tr("Site"), tr("Links to it are")});
  list->header()->setStretchLastSection(false);
  list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  list->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  auto fill = [list] {
    list->clear();
    for (const auto& [key, answer] : SiteTrust::all()) {
      QString shown = key;
      if (shown.startsWith(QLatin1String("mailto:"))) shown.remove(0, 7);
      auto* item = new QTreeWidgetItem(list, {shown, answer == SiteTrust::Answer::Allow ? tr("Allowed") : tr("Blocked")});
      item->setData(0, Qt::UserRole, key);
    }
  };
  fill();

  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
  QPushButton* remove = buttons->addButton(tr("&Remove"), QDialogButtonBox::ActionRole);
  QPushButton* removeAll = buttons->addButton(tr("Remove &All"), QDialogButtonBox::ActionRole);
  auto update = [=] {
    remove->setEnabled(!list->selectedItems().isEmpty());
    removeAll->setEnabled(list->topLevelItemCount() > 0);
  };
  update();
  QObject::connect(list, &QTreeWidget::itemSelectionChanged, &dlg, update);
  QObject::connect(remove, &QPushButton::clicked, &dlg, [=] {
    for (QTreeWidgetItem* item : list->selectedItems())
      SiteTrust::remember(item->data(0, Qt::UserRole).toString(), SiteTrust::Answer::Ask);
    fill();
    update();
  });
  QObject::connect(removeAll, &QPushButton::clicked, &dlg, [=] {
    for (const auto& entry : SiteTrust::all()) SiteTrust::remember(entry.first, SiteTrust::Answer::Ask);
    fill();
    update();
  });
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

  auto* all = new QVBoxLayout(&dlg);
  all->addWidget(note);
  all->addWidget(list, 1);
  all->addWidget(buttons);
  dlg.resize(460, 340);
  dlg.exec();
}
