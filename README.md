# PDFEditZD

A lightweight PDF viewer and editor for everyday documents, made to replace Adobe Acrobat for
basic work. It's one program and a few DLLs: no background services, no updater, no tray
icon. It runs from a folder as it is, or from a small Setup program that installs it for one
user and lists it among the programs that open PDF files.

Built with C++20, Qt 6 Widgets and [PDFium](https://pdfium.googlesource.com/pdfium/) (the PDF
engine in Chrome). Windows comes first, through MSYS2. It builds on Linux too.

Status: **version 0.1.0**, the first release, in everyday use and out for testing since
December 2026. The three planned phases are done (viewing and page editing; comments, forms,
Fill & Sign and stamps; Edit PDF, the print dialog, Word and picture import), and so is what
came after them: Organize Pages, links, side panels, several windows and the Windows
installer. Export to Word and Excel is planned for a later update.

## What works

| Area | Status |
| --- | --- |
| Viewing | Continuous scrolling, rendered in tiles on a worker thread, with a quick preview while tiles arrive. Zooming shows the page at its old sharpness until the new tiles are in, and an edit keeps showing the page as it was until it's redrawn, so nothing flashes blank. Documents open fitted to the page; fit width, fit page, actual size, zoom from 8% to 6400% (Ctrl+wheel zooms at the cursor). |
| Tabs | Each document opens in its own tab, with its own thumbnails, comments, undo and find results. Ctrl+Tab / Ctrl+Shift+Tab switch tabs and Ctrl+W closes one. Opening a file that's already open goes to its tab. While nothing is open, a welcome page lists recent files. One copy of the program runs: PDFs opened from Explorer (one, or several selected and opened together) open as tabs in the window used last, which comes to the front. Drag a tab off the tab bar to give it a window of its own (as in Explorer and Acrobat), or onto another window to move it there; a window's only tab moves the window. File > Exit closes every window. |
| Tools | Select tool (V): click a comment to select it (and drag to move it), drag over text to select it, or drag anywhere else to move the page. Hand tool (H): dragging always moves the page. The middle button always moves the page. Esc steps back: out of a drag, then the selection, then to the Select tool. |
| Edit PDF | Edit PDF (on the main toolbar, or Edit > Edit PDF) changes the page's own content, as in Acrobat; its toolbar takes the comment tools' place while it's in use. The page's text shows in dotted boxes, gathered the way it reads: lines into paragraphs, with superscripts ("16th") in their line. Click a box to select it and drag to move it (or use the arrow keys; Shift moves ten points); Delete removes it. Click selected text again (or double-click it) to type in it, right on the page. The text keeps its fonts: bold words stay bold, and the font, size, color, Bold and Italic controls change the characters selected while typing (or all of it if none are). Alignment (left, center, right, justified) is kept from the page and can be changed; paragraphs wrap again in their box as you type (drag the handle on either side of the box to make it wider or narrower, as in Acrobat; the editor breaks its lines where the page will), numbered items keep their tab stops, and a single line grows. Deleting all of a box's text deletes the box. Shapes and drawings (a logo, a line) are outlined when the mouse is over them; click one, Shift+click to add more, or drag a box around several (the whole logo, say). The selection moves, resizes by its handles (corners keep the shape, Shift lets them stretch), turns by the round handle above it (Shift: in steps of 15 degrees), and Rotate Left/Right and Flip Horizontal/Vertical turn or mirror it. Add Text starts new text where you click; Add Image puts a picture in the middle of the page, ready to move or resize; an SVG drawing goes in as vector content (sharp at any size, with its gradients and transparency) at its own size. Text in PDF's standard fonts (Helvetica/Arial, Times, Courier) is written with them; other fonts, and characters the standard fonts lack, are embedded from the computer's font files. Cut, Copy and Paste work on what's selected, between documents too, and paste it where it was on its page (as Acrobat does); a picture copied from another program pastes as a picture, and what's copied here pastes into other programs as a picture. Arrange (Edit menu, the toolbar or a right-click) brings the selection to the front, sends it to the back, or moves it one step (Ctrl+Shift+], Ctrl+], Ctrl+[, Ctrl+Shift+[). Ctrl+A selects everything on the page; right-click for Cut, Copy, Paste, Delete, Rotate, Flip and Arrange. Every change is one undo step. Text on rotated pages can be moved but not typed in. |
| Comments | A Comment Tools toolbar has Highlight, Underline, Strikethrough (drag over text, or select text first and click the tool, or use Ctrl+Shift+H/U/X), Sticky Note, Text Box, Text Callout, Pen, Rectangle, Ellipse, Line and Arrow. A text callout is a text box with a leader line to what it's about, as in Acrobat: press on that point, drag to where the text goes, and type (a click alone puts the box up and to the right). Holding Shift while drawing a line or an arrow keeps it at a multiple of 45 degrees. Selected comments can be moved, by dragging or with the arrow keys (a point at a time, ten with Shift; stamps, signatures and what Fill & Sign places move the same way), and rectangles, ellipses, text boxes and callouts resized by the handles on their corners and sides. A selected line or arrow has a round handle on each end, and a callout on its arrow's tip and the leader's bend: drag one to move that point (Shift: 45 degrees). Dragging a callout's box moves the box (the arrow stays pointing where it was); dragging its leader moves all of it. The toolbar's style controls (color, fill color or no fill, opacity, line width, and for text boxes font, size, text color and alignment) change the selected comment, or what the tool makes next; a fill can be added or taken away at any time. Arrowheads grow with the line width, as in Acrobat. Text boxes are typed in right on the page: click (or drag out a box) and type, and the box grows as the text does. They can be in any font on the computer (Fill & Sign text keeps to Helvetica, Times and Courier). Double-click one to type in it again; Esc or a click elsewhere finishes. Double-click any other comment to edit its text, press Delete to remove it, or right-click for a menu. Hovering shows a comment's text (turn that off with View > Show Comment Text on Hover, for AutoCAD drawings, which save all their text as comments too). Every change can be undone. |
| Stamps | The Stamp button on the Comment Tools toolbar shows your favorite stamps; the rest are in its Standard menu (Acrobat's stamps: Approved, Reviewed, Received and Revised say who stamped and when; Drafting is an office date stamp: "DRAFTING" over a box with the day's date, and your name (the comment author name) under it; Not Approved, For Approval, Preliminary, Confidential, For Comment, Information Only, Copy, Reference, Obsolete and Void) and its Custom menu (stamps of your own). The star beside a stamp makes it a favorite, or not. Add a Stamp from a File takes a drawing (SVG, or PDF and Illustrator files: kept as shapes, sharp at any size) or a picture, and asks for a name to know it by (shown when the mouse is over it, and in the Custom menu's Rename and Remove lists). Click to place one; it can be moved and resized (keeping its shape) like any comment. A placed stamp copies with Ctrl+C (or a right-click) and pastes with Ctrl+V at the same size and in the same place, on any page of any open document, so a series of drawings can be stamped alike; on a smaller page it's moved in from the edge, and pasted again on the same page it goes a little down and right. Stamps copy just as they are: an Approved stamp keeps its name and time. Sticky notes, text boxes, shapes, lines and drawings copy and paste the same way. |
| Form fields | Fillable PDF forms: fields are tinted (Fill & Sign > Highlight Form Fields). With the Select tool, click a text field to type in it on the page, click check boxes and radio buttons to set them, and pick from drop-down and list boxes. Tab and Shift+Tab go from field to field (Space sets a check box or opens a list). Each change is one undo step, read-only fields stay as they are, and other readers show the values as filled in. |
| Fill & Sign | A Fill & Sign toolbar for forms without fields: Add Text (type on the form, no box; it grows as you type), Checkmark, Cross, Dot and today's Date, placed with a click. These tools stay in use, so a form fills in one click after another: clicking elsewhere finishes the text and starts the next, clicking text already placed types in it again, and Esc (twice while typing) goes back to the Select tool. The check mark, cross and dot show under the mouse before they're placed. Smaller and Larger (the A buttons, or - and + while the pages have the keyboard) change the size of what's about to be placed (marks, text, signatures, initials, stamps) and it's remembered; with the Select tool they resize the selected mark, signature or stamp, or the selected text's size. Fill & Sign text has one color, set with the color button. Sign places your signature or initials: draw one with the mouse or a pen, type it in a handwriting font, or import one: a drawing of it (SVG or PDF, kept as shapes in its own colors, sharp at any size) or a photo or scan (its paper is made clear). Saved signatures are kept for next time (the Sign button's arrow lists them, exports them as SVG or PDF drawings, and removes them). A signature or initials stay ready to place again and again until Esc or another tool. Clicking a signature field signs there. Signatures can be moved and resized. File > Save as Flattened saves a copy in which comments, signatures and form fields are part of the page and can't be changed. These are visible signatures, like ink on paper, not certificate-based digital signatures. |
| Comments panel | F6 lists every comment by page, with author, date and text. Click one to go to it, double-click to edit it, Delete to remove it. The author name is your login name unless set in Comment > Comment Author Name. |
| Text | Select by dragging, including across pages (the view scrolls when you drag past an edge). Double-click selects a word and triple-click a line; Shift+click extends the selection. Ctrl+A selects all, Ctrl+C copies, Esc clears. |
| Find | Ctrl+F opens a find bar that searches as you type, on a thread of its own, so the window stays responsive on documents of thousands of pages. Every match is highlighted. Enter/F3 goes to the next match and Shift+Enter/Shift+F3 to the previous one. Match case and Whole words options. A phrase is found even where it wraps to the next line. |
| Links | Click a link with the Select or Hand tool (the mouse turns into a pointing hand, and a tip shows where it goes). Links to another page of the document go there. Before a link to a web page is opened in your browser, or one to an email address in your email program, a Security Warning names the site (and shows the whole address) with Allow, Block and Cancel; tick "Remember this action for this site for all PDF documents" to have that site opened, or blocked, without being asked again. Edit > Allowed and Blocked Sites lists what's remembered and takes answers back. Web and email addresses written out in a page's text work as links too. Nothing else is ever opened: links to files or programs, and any other kind of address, are refused, and links that run scripts do nothing. Right-click a link for Open Link and Copy Link Address. |
| Navigation | Two rows of tools: the main toolbar (open, save, print, undo, Select, Hand, Edit PDF, pages, zoom, Find), and under it the comment tools (or Edit PDF's while it's in use) and the Fill & Sign tools; View hides either set. The side panel, as in Acrobat: buttons down the left edge show Page Thumbnails (F4), Bookmarks (click one to go there), Attachments (open, save, attach or delete files attached to the PDF) and Layers (click the eye to hide or show a layer, as AutoCAD drawings have them; only how the pages look here and print, not saved), or hide it. Actual Size (Ctrl+1), Fit Width (Ctrl+2) and Fit Page (Ctrl+0) on the toolbar. Page number box, Home/End, Left/Right, Space/Shift+Space. View > Full Screen (F11) shows only the pages, for meetings and presentations: no menus, toolbars, panels, tabs or scroll bars (the keys, wheel and shortcuts still work; F11, Esc or the right-click menu end it). |
| Files | Open (and drag and drop), password-protected files, Open Recent, Save, Save As. Saves go to a temporary file first, then replace the original. |
| Pages | Pages > Organize Pages shows the document's pages in a grid of thumbnails in place of the page view, as in Acrobat: click to select (Ctrl+click adds or takes away a page, Shift+click a run, Ctrl+A all; the arrow keys move); hovering a page shows buttons to turn it either way or delete it (they stay where they are while a page is turned, so it can be turned again without moving the mouse); hovering the gap between two pages shows a line that inserts pages there (from a file, or a blank one) when clicked; and dragging pages (several at once if selected) drops them between others, scrolling when near the top or bottom. Its toolbar turns, deletes, inserts after, extracts or splits the selected pages, and sizes the thumbnails (or Ctrl+wheel); double-click a page (or Close) to go back to the pages there. Every change is one undo step. Drag thumbnails to reorder (several at once with Ctrl/Shift-click). Insert a blank page, or Insert Pages from File: PDFs, Word documents (.docx, .doc, .rtf; converted with Microsoft Word, or LibreOffice if Word isn't installed) and pictures (each becomes a page the size of the page it goes after), several files at once. Rotate, delete (Delete key in the thumbnails). Extract Pages saves pages (like "1-3, 5, 8-") as a new PDF, or each as a file of its own, and can delete them here afterwards. Split Document saves the document as several PDFs of so many pages each. Extracted pages keep their form fields. |
| Undo | Ctrl+Z / Ctrl+Y for every page edit. The view stays where it is (it moves only to show a change that's out of sight). The title bar's modified marker follows undo and redo back to the saved state. |
| Printing | A print dialog like Acrobat's: printer and its Properties, copies, grayscale, pages (all, current, a range, in reverse), and a preview of each sheet to flip through. Page Sizing & Handling: Fit, Actual Size, Shrink oversized pages, or a custom scale, and **Choose paper source by PDF page size**, which prints each page on paper of its own size: the printer's paper of that size, else the smallest one it fits on (a drawing a little under 34 x 22 goes on ANSI D), else the driver's custom size made the page's size (a plotter's roll), from whichever tray or roll holds it. The preview names the paper. Orientation (auto, portrait, landscape), both sides, and comments and forms printed or not. Page Setup picks the paper size and source (tray) by hand. Rendered at the printer's resolution. The printer's papers and the one chosen for each page are written to `pdfeditzd.log`. |

## Building on Windows (MSYS2 UCRT64)

In the **MSYS2 UCRT64** shell:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-cmake \
    mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-qt6-base mingw-w64-ucrt-x86_64-qt6-svg \
    mingw-w64-ucrt-x86_64-harfbuzz mingw-w64-ucrt-x86_64-pkgconf
cd /c/Users/corey.holt/Projects/PDFEditZD
cmake -S . -B build-win -G Ninja
cmake --build build-win
ctest --test-dir build-win --output-on-failure
./build-win/bin/pdfeditzd.exe
```

The first configure downloads a pinned PDFium build (about 4 MB, SHA-256 checked) into the
build folder. If you're offline, download `pdfium-win-x64.tgz` from
[pdfium-binaries](https://github.com/bblanchon/pdfium-binaries/releases), unpack it, and pass
`-DPDFZ_PDFIUM_DIR=C:/path/to/it`.

That build runs from the UCRT64 shell, which puts Qt's DLLs on the PATH. To get a folder that
runs from Explorer or on a PC without MSYS2:

```sh
cmake --build build-win --target deploy
```

It makes `build-win/deploy/PDFEditZD/`, holding `pdfeditzd.exe`, `pdfium.dll`, the Qt and
MinGW DLLs, Qt's plugins and the licenses (the programs there are stripped of debugging
information; the ones in `build-win/bin` keep it). Copy or zip that folder as it is. To
uninstall, delete it. Settings are kept in `%APPDATA%\PDFEditZD\PDFEditZD.ini`, and Qt's
warnings go to `pdfeditzd.log` beside it (started fresh each run), which is the place to look
when something goes wrong: Help > Open Log Folder shows it. The log also names the printer's
papers and the one chosen for each page printed, and gets a "Busy while idle" line if the
program keeps a processor busy while nobody is using it (what it was drawing and which events
it was handling).

## The Windows installer

For other people's PCs there's a Setup program, made from that folder with
[Inno Setup](https://jrsoftware.org/isdl.php) (6.3 or later; install it once, for example with
`winget install JRSoftware.InnoSetup` from PowerShell):

```sh
cmake --build build-win --target installer
```

It builds the app, deploys it and makes `build-win/installer/PDFEditZD-<version>-Setup.exe`,
with its SHA-256 in a `.sha256` file beside it. The script is `installer/PDFEditZD.iss`.

Setup installs for the current user (`%LOCALAPPDATA%\Programs\PDFEditZD`), so it needs no
administrator; `PDFEditZD-<version>-Setup.exe /ALLUSERS`, run as an administrator, installs
for everyone on the PC (`C:\Program Files\PDFEditZD`), and `/VERYSILENT /SUPPRESSMSGBOXES`
installs without showing anything. It adds a Start Menu shortcut, registers PDFEditZD as a
program that opens PDF files, and is removed from Settings > Apps > Installed apps. A newer
Setup run over an older version upgrades it. Settings, saved signatures and custom stamps
(`%APPDATA%\PDFEditZD`) are left alone by upgrades and by uninstalling.

**Making it the default for PDFs.** Windows doesn't let a program make itself the default,
so the person does it once: Setup's last page offers to open Settings > Default apps at
PDFEditZD (set `.pdf` there), or right-click any PDF > Open with > Choose another app >
PDFEditZD > Always.

**"Windows protected your PC".** Setup isn't signed with a code-signing certificate, so
SmartScreen shows that the first time a downloaded copy is run: More info > Run anyway.

### Releasing a version

1. Set the version in the top `CMakeLists.txt` (`project(PDFEditZD VERSION x.y.z ...)`). The
   About window, the `.exe`'s properties and Setup all take it from there.
2. `cmake --build build-win --target installer`, then `ctest --test-dir build-win`.
3. Try Setup on a PC that doesn't have MSYS2 (or in Windows Sandbox): install, open a PDF from
   Explorer, print, uninstall.
4. Commit, then tag it with the version: `git tag vX.Y.Z` (`v0.1.0` for the first), then
   `git push origin main --tags`.
5. On GitHub: Releases > Draft a new release, pick the tag, attach
   `PDFEditZD-<version>-Setup.exe`, and write what changed.

## Building on Linux

```sh
# Fedora / Nobara
sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel qt6-qtsvg-devel harfbuzz-devel
# Ubuntu / Debian
sudo apt install cmake ninja-build g++ qt6-base-dev qt6-svg-dev libharfbuzz-dev pkg-config

cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
./build/bin/pdfeditzd some.pdf
```

The core library, `pdfz-info` and the tests need only a C++20 compiler, so they build without
Qt (`-DPDFZ_BUILD_APP=OFF`). HarfBuzz is optional: without its subsetter, Edit PDF embeds whole
font files (CMake says so). `-DPDFZ_SANITIZE=ON` builds with the address and undefined-behavior
sanitizers. Under KDE Plasma's global menu, the Fill & Sign menu's name is written with a
full-width ampersand, because the panel shows a plain one doubled.

## pdfz-info

A command-line view of what the core library sees, handy for checking a problem file:

```sh
pdfz-info file.pdf                          # version, metadata, and for each page its size,
                                            # comments, form fields and links
pdfz-info file.pdf --render 3 page3.bmp --dpi 150
pdfz-info file.pdf --password secret
```

## Layout

```
src/core          pdfz: PDFium behind a small thread-safe C++ API, with no Qt
                  (Engine; Document: open, render, page edits, save; EditHistory: undo
                  snapshots; compact: what's left out of, and added to, a file as it's
                  saved; PageText: characters and their boxes, hit-testing, selection;
                  annotations: comments, markups and stamps; forms: form fields;
                  content + objects: the page's own text, pictures and shapes, for
                  Edit PDF (editing, draw order, copy and paste) and as shapes for stamps;
                  outline: bookmarks, attached files and layers; links: link annotations
                  and addresses in the text; geometry: the page frames)
src/app           the Qt 6 app: MainWindow (menus, toolbars, tabs), DocumentTab (one open
                  document), DocumentView (tiled continuous view, selection, the markup
                  tools), PageRenderer (worker thread + image caches), ThumbnailPanel (drag
                  to reorder), PageOrganizer (Organize Pages' grid), CommentsPanel, CommentDialog, Markup (annotation cache,
                  hit-testing, tool styles, text box appearances), InlineTextEdit (typing
                  in a text box or form field on the page), Forms (field cache), Signatures
                  + SignatureDialog (draw, type or picture; saved ones), Stamps, ToolIcons,
                  TextSearch (search thread) + FindBar, ContentEdit + Fonts + RichText
                  (Edit PDF), VectorArt (SVG and PDF drawings for stamps and signatures),
                  Printing (the print dialog) + PrintBackend + WinPrint (Windows printing
                  through the driver: paper sizes and trays per page), OfficeImport (Word
                  documents and pictures as pages), SidePanels (bookmarks, attachments,
                  layers), Links (the link cache, the Security Warning, remembered
                  sites), DocumentTabs (tabs dragged into windows of their own),
                  SingleInstance (a second start hands its files to the running copy),
                  ActivityMonitor (the log's "Busy while idle" report),
                  pdfeditzd.rc.in (the .exe's icon and version information)
src/icon          the program's icon: PDFEditZD.ico (in the .exe) and an SVG per size (the
                  windows' icon)
src/tools         pdfz-info
tests             doctest unit tests for src/core
cmake             PDFium download/import, Windows deploy script, the installer's build step
installer         PDFEditZD.iss: the Inno Setup script for the Windows Setup program
third_party       doctest (MIT)
```

PDFium isn't thread-safe. Every call into it goes through `pdfz::engineMutex()`, so the UI
thread can lay out pages while the worker threads render and search. A document keeps its
few most recently used pages parsed, because parsing a page is the slow part (over 100 ms
for a heavy drawing) and every render, text extraction and comment edit needs it. Page text is extracted once into
plain C++ data (`pdfz::PageText`), so hit-testing on every mouse move never waits for PDFium.

Comments are standard PDF annotations, so other readers show and edit them. Their
appearances are saved in the file. PDFium draws them for highlights, underlines,
strikethroughs, notes, ink, rectangles and ellipses. Text boxes get one built here: the text,
wrapped to the box, as glyph outlines, so they look the same in every reader without
embedding a font (a text box in a font of the computer's names Helvetica in its /DA, for
readers that redraw it, and keeps the family in pdfz's style record). Lines and arrows are saved as ink (PDFium can't create line annotations),
with "Line" or "Arrow" as their subject. A callout is a text box (/IT /FreeTextCallout) whose
appearance draws the leader too; its leader (/CL), arrowhead (/LE) and box (/RD), which
PDFium can't write, are added to the file as it's saved, from pdfz's own record of them. An SVG
added in Edit PDF is drawn into a one-page PDF by Qt SVG and Qt's PDF writer, and that page
goes on the page as a form XObject. While a text box is typed in, it's hidden in the
document (the editor shows its text), and the change is one undo step when the typing ends. As in Acrobat, a highlight's comment text starts out as
the text it marks.

Form fields are filled through PDFium's form layer (as if typed or clicked), so each field
keeps its own formatting and appearance. That layer draws fields over everything else, so
where a comment or signature overlaps a field, the page is drawn a second time without
comments and the two are combined, keeping the comment on top as it is in the file. There is
no JavaScript: forms that calculate totals by script don't calculate.

Signatures, initials, check marks and stamps are Stamp annotations whose appearance pdfz builds
from filled outlines (pen strokes given their width, typed names as glyph outlines) or a
picture with transparency, so they scale cleanly when resized and look the same everywhere.
Saved signatures are kept in `signatures.json` in the app's data folder
(`%APPDATA%\PDFEditZD\PDFEditZD` on Windows), and picture stamps in `stamps` beside it.

Edit PDF works on the page's content through PDFium's page objects. Text objects that share
a baseline become lines (smaller, raised text in a line is a superscript of it), and lines a
regular distance apart, of a size, lined up on the left, the right or the middle, become a
paragraph; a line breaks the paragraph there if the next line's first word would have fitted
on it. Each block's text is kept in runs of one font, size and color. Editing replaces the
block's objects with new ones, one per run and line, laid out with the matching fonts on the
computer (Arial, Liberation Sans or the like for Helvetica), so the text wraps where it will
print. While a block is typed in, its objects are hidden, and the change is one undo step when
the typing ends. Text keeps the font it's in: Helvetica, Times and Courier (PDF's own fonts)
are written as such, any other font (Arial, Georgia, RomanD) is embedded, only the characters
written (HarfBuzz's subsetter; whole files if it's missing). Embedded fonts are shared by every
edit that writes the same characters in them. A PDF's font is known by the embedded font's own
name table when it has one (Microsoft Print to PDF calls its fonts "CIDFont+F1" and gives no
weight: those are Arial and Arial Bold). A font's file is found by reading the name tables of the installed font files (so
"Roboto Mono" is found whatever its file or registry entry is called), and a PDF's font name
("RobotoMono-Regular", "RomanD") is matched to an installed family. Text in a font without a
space character (AutoCAD's RomanD) is written word by word, where the spaces put the words. Shapes, pictures and groups of them are moved, scaled, turned and flipped by
changing their matrices (and their clipping with them). On a page turned by /Rotate (as CAD
programs often plot drawings) the content is read in the page's own space, not turned upright,
so nothing else on the page turns when one thing is moved.

Pages PDFium draws poorly below their detail are drawn two or three times as large and scaled
down: scans (PDFium shrinks a picture by dropping pixels, which makes scanned text blotchy) and
logos made of many small shapes, each filled and outlined with a hairline, as AutoCAD writes
them (PDFium draws a hairline a whole pixel wide, so at screen size they swelled into each
other). Scaling down averages each block of pixels, leaning a little toward its darkest so thin
lines keep their weight. Other pages, and printing, are drawn as before.

Lines thinner than a pixel (AutoCAD outlines each triangle of a filled shape with a zero-width
line) are drawn with round corners rather than mitered ones, at any zoom and when printing:
PDFium draws such a line a whole pixel wide, and a miter at a sliver's sharp corner stuck out
several pixels past it, so filled shapes (an angle sign, a logo's edges) looked hairy. Only
the page as drawn changes; the file keeps its corners as they were.

Each edit embeds the characters it needs from the font (a subset), and each subset is named
with a subset tag ("KXQBWF+ArialMT"). PDFium gives fonts with the same name the same resource
when it writes a page, so untagged, a later edit or saving drew earlier edits' text in another
subset's glyphs, garbled. Arial Narrow (whose typographic family is "Arial") is told apart
from Arial by its width.

PDFium makes an appearance for an annotation that came without one when it draws the page.
AutoCAD puts an invisible comment, with no appearance, over each piece of SHX text (so the
text can be searched); saved with PDFium's empty box, Acrobat showed every one with a comment
icon. Annotations that came without an appearance are saved without one again (pdfz's own
keep theirs).

PDFium saves every object it has held, used or not, and an edit reads the page through a copy
of its fonts and pictures, so files grew with every edit. Saving now leaves out the objects
nothing refers to (the file PDFium wrote is plain enough to go through quickly), so a file
stays its size however often it's edited.

PDFium rewrites only the content streams that hold changed objects. Word starts some shapes
(a logo) in one content stream and finishes them in the next, and rewriting one of those
streams garbled everything drawn after the shape. So before an edit, the page's objects are
read again from its streams joined into one, and all go back into one stream.

Printing on Windows goes straight to the printer driver (DEVMODE, `DeviceCapabilities`,
`ResetDC` before each page), which is what makes a different paper size and tray per page
possible; Qt's printing can't change the tray. Elsewhere it uses Qt's printing, without trays.
Word documents are converted to PDF by Word itself, driven from a hidden PowerShell process, so
the pages look as Word prints them.

Undo keeps whole-document snapshots (the bytes of a PDF) rather than inverse operations.
PDFium can't put a deleted page back, only import a copy of it, and bookmarks, links and form
fields pointing at the original page would quietly break. While a document is unedited, its
snapshot is the file it was opened from, at no cost. Snapshots are capped at 768 MB in total,
oldest first.

## Roadmap

1. ~~**Phase 1, basic editing:** undo/redo for page edits, drag to reorder thumbnails, text
   selection, copy and search, markups and comments with a comments panel, tabs.~~ Done.
2. ~~**Phase 2:** Fill & Sign (form filling, and visible signatures drawn, typed or from a
   picture), stamps, extract and split pages.~~ Done.
3. ~~**Phase 3:** Edit PDF (text and pictures), a print dialog like Acrobat's with paper and
   tray by page size, and Word documents and pictures in Insert Pages from File.~~ Done.
4. ~~**After phase 3:** vector stamps and signatures, copy and paste of comments and stamps,
   text callouts, one running copy with tabs that drag into windows, the side panel
   (bookmarks, attachments, layers), Organize Pages, links with a security warning, and the
   Windows installer (version 0.1.0).~~ Done.
5. **Later:** export to Word and Excel. This is a layout-analysis problem: rebuilding
   paragraphs and tables from positioned text. It will be a separate module, and good results
   are expected on simple documents.

Out of scope: requesting e-signatures, Protect, Scan & OCR.

## License

GPL-3.0-only (see `LICENSE`). PDFium is BSD-3-Clause and Apache-2.0 (the pdfium-binaries
packaging is MIT). Its license and those of its dependencies are shipped in
`licenses/pdfium/` of a deployed folder. The Windows package also holds Qt 6 (LGPL-3.0), the
GCC runtime and the libraries Qt uses: `THIRD-PARTY-NOTICES.txt` lists them, and their
license texts go in `licenses/` too. doctest is MIT.
