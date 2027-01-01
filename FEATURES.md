# MediaGallery - Features

Everything the app can do, including keyboard shortcuts and where it keeps its
data. [README.md](README.md) gives one sentence per area; the limits of each
feature are in [LIMITATIONS.md](LIMITATIONS.md).

Some features need optional libraries: **ZLIB** for the DOCX editor,
**Tesseract** for text recognition in scanned PDFs, **Hunspell** plus a
dictionary for spell checking. Without them the app runs normally and says why a
feature is off.

---

## Media Formats
- **Images**: JPG, PNG, GIF, BMP, WebP, TIFF, HEIC, HEIF, AVIF, SVG, ICO, RAW (CR2, NEF, ARW, DNG)
- **Videos**: MP4, MKV, AVI, MOV, WMV, WebM, M4V, MPEG, 3GP, OGV, TS, M2TS, VOB, RMVB, ASF, DIVX
- **Audio**: MP3, FLAC, WAV, OGG, AAC, M4A/M4B, WMA, Opus, AIFF, APE, ALAC, MP2, AC-3, E-AC-3, DTS, MIDI and more
- **PDF**: pages with a thumbnail sidebar, including embedded audio and video; a page that is still being drawn after a moment shows a spinner
- **Text files**: plain text, source code, configuration files, logs - all editable in the app
- **Markdown**: `.md` and `.markdown`, shown formatted, one click or `Ctrl+R` away from the editable text
- **Tables**: CSV and TSV, plus DATEV booking batches
- **Word documents**: DOCX, in a built-in editor
- **HTML**: live preview next to the editable source

A `.ts` file can be TypeScript or a video; the app checks the first bytes to tell
which. Files without an extension such as `LICENSE`, `README`, `Makefile` or
`Dockerfile` open as text.

---

## Gallery & View

**Layout**
- **Tiles or list** (*Settings ▸ View*): a grid of tiles, or one row per file with small artwork, name, tag dots and file type; each tile builds only what the chosen view shows, so switching takes a fraction of a second even in large folders
- **Size**: `Ctrl` with `+`/`-` or the mouse wheel changes the tile size (1 to 25 columns) or, in the list, the row height. Changes in the settings apply immediately; when the window or split width changes the number of columns, the file at the top stays in place
- **Previews**: images, PDFs and text files show their content on the tile; videos show their first frame, converted by the app itself without loading the graphics driver (about 300 MB less memory with the first video); text files in the editor's syntax colours. Each kind can be switched off in *Settings ▸ View* to save memory - the tile then shows the file type
- **Scrolling**: a mouse wheel that moves the view at a constant speed, also with fine-grained wheels that report small parts of a notch (each notch ends after 0.12 s; in the gallery, the text editor and formatted Markdown it moves about 12 % of the view, in Word files about 23 %, in small steps), a touchpad that stops right after your finger, scrollbar, or keys (`Up`/`Down`, `Page Up`/`Page Down`, `Home`/`End`); animations follow the refresh rate of the screen the window is on, also on a 144 Hz monitor next to a 60 Hz laptop screen
- **Compact mode** (`Alt+S`) and **cover mode** (`B`). The compact mode applies to one half of the window; the last choice is kept for the next start and for a newly opened half

**Folders**
- **Subfolders appear as tiles**, always first. A click opens a folder in place, right below its tile, as deep as you like; a double click makes it the main level, and `Alt+<-` takes you back
- An opened folder has a lighter background, indented contents and its own header with *Open folder*, *Create*, *New folder* and *Extract*
- Each folder tile shows how many media are inside
- **Search and filters include subfolders** below the open folder; folders with hits open by themselves and close again when you clear the search
- **Live folder watch**: files added, replaced or deleted by other programs appear automatically; only their tiles change, your selection and scroll position stay
- **Bookmarks** (*Folder* menu, *Settings ▸ Bookmarks*): save folders under a name, sorted into groups and subgroups. Groups fold open and closed in the menu, and can be rearranged by drag and drop in the settings
  - **A group can be bound to a folder**: clicking the group in the menu opens that folder, and you tick which of its subfolders - at any depth - appear in the menu. A ticked folder inside another ticked folder is listed one level below it. The others stay reachable through the folder itself. A bound group can still hold other bookmarks and subgroups
  - Renaming or deleting a folder in the app updates its bookmark; undoing the deletion brings the bookmark back
  - A folder that was renamed, moved or deleted **outside the app** is shown greyed out with an orange warning triangle, in the menu and in the settings, so you can fix or remove it

**Selecting and moving files**
- **Select like in a file manager**: `Ctrl`+click, `Shift`+click, drag a rectangle over empty space, `Ctrl+A` for everything the filter shows, `Esc` to clear
- Everything then works on the whole selection: dragging, tagging from the right-click menu, and deleting - which is one undo step
- **Copy and paste** with `Ctrl+C` / `Ctrl+V`, also between the app and your file manager
- **Drag files onto a folder tile, a bookmark or the other half of the window** to move them there (or copy - *Settings ▸ General*). Tags, category, date, your notes and the backup copy (`.bak`) move along; a copy takes notes and backup too. If the name is taken - also by notes or a backup left there without their file - you are asked: replace, rename or cancel. *Replace* removes the old file with its notes and backup, and only once the new one is safely in place; if anything fails, both folders stay as they were. `Ctrl+Z` undoes it. If the file is open in an editor, its tile closes first; with unsaved changes it is not moved and you are told which file it is. A copy, a move to another drive and undoing such a move run in the background, the window stays usable
- While you drag, a bar with your bookmarks and the folders currently in the gallery appears at the bottom, and the pointer at the top or bottom edge scrolls, faster the closer it is to the edge and equally fast on every screen
- **Drag files out** into other programs - always as a copy
- **Drop files from outside** into the folder under the pointer
- **Delete** with the `Delete` key or the right-click menu. Files go to the trash; `Ctrl+Z` brings them back together with their tags, category and date. `Enter` confirms, `Esc` cancels. A file that is still unsaved or busy in an editor is kept and named in the status line; with several files selected, only that one stays. Several files come back as one step, all or none

**Save as PDF from the gallery**
- Right-click a text, Markdown or table file - or a selection - and choose *Save as PDF*: each file gets its own PDF next to it, never overwriting an existing one
- The same choices as in the viewer: printer-friendly or as shown, portrait or landscape. Images and other files in the selection are skipped

**Viewing files**
- **Fullscreen view** by double click; `->` / `<-` move to the next or previous file, random mode picks one at random. Two seconds after you close or leave a file, the memory it used is given back; a minute after the last file is closed, cached drawing data and unused parts of the interface go back as well (about 12 MB)
- **True fullscreen** (`F`): hides the window frame and all bars. Moving the mouse to the top edge brings the header back
- **Images** zoom with the mouse wheel in even 15 % steps per notch; a touchpad or fine wheel zooms by its share of a notch instead of jumping. Images are decoded only as large as shown. A picture that fits the window is decoded at exactly its size on screen and shown pixel for pixel, as sharp as a direct downscale of the full file, in one step on every graphics backend. Zoomed in, it is drawn in tiles: with the graphics card they are uploaded piece by piece and no second copy stays in memory; in software mode each zoom level is drawn once, so panning stays smooth and sharp. In software mode the zoomed picture is computed by the app's own vectorised filter, about a fifth of the CPU of the renderer's. A fast zoom skips the work of stages already overtaken. While the viewer decodes, the gallery waits with new thumbnails (at most two seconds per thumbnail), so a picture opens and zooms at full speed even while a large folder is still being previewed. Zooming back to fit shows the sharp fitted picture at once and keeps using it, without reading the file again, and the extra memory of the zoomed stage is freed within a second. Switching to the next picture keeps the current one unchanged until the new one is ready, then shows it fitted
- **Document menu** in the header of an open file: date and metadata, source/preview or table/raw file, and the actions of that file type
- The window title shows folder and file
- **Split view**: up to four files side by side in one window. Drag the dividers to resize, drag a header to rearrange the layout, `Esc` closes one file
- **Two galleries side by side** (*View ▸ Split window*): each half has its own folder and filters, with a draggable divider; both halves follow it and turn sharp together when you let go. The same folder may be open in both. Each half opens up to two files. Keyboard shortcuts act on the half under the mouse pointer, for the gallery and for open files alike. *View ▸ Swap panes* or dragging a half's bar swaps them; both halves come back on the next start
- **Page animation**: slide or fade (*Settings ▸ General*)

---

## Text Editor
- **Saves by itself**: when you leave the file, switch to another, and at an adjustable interval. `Ctrl+S` works too; a dot in the status bar shows unsaved changes
- **Large files open without freezing**: reading, colouring and line layout happen in the background, so the window stays responsive; a 20,000-line file appears after about a second, the first key responds at once, and closing it while it loads does not wait. While it loads, line numbers and grey placeholder lines show where the text will appear, with a soft light running down over them
- **Syntax colouring for 28 languages**, including C/C++, Python, Java, JavaScript/TypeScript, C#, Go, Rust, PHP, Swift, Kotlin, shell, Ruby, Lua, CMake, YAML, SQL, HTML/XML, CSS, JSON, INI/TOML, QML, assembly (`.s`, `.asm`, `.inc`) and Markdown. HTML also colours the CSS and JavaScript inside it
- **Folding**: collapse functions, blocks, sections or headings from a bar next to the line numbers; in C-style code also each branch of an `#if`. The file itself is not changed; a click never puts the cursor into folded lines, also not above or below the text
- **Find and replace** (`Ctrl+F`): hit counter, match case, whole words, all hits highlighted; each match is shown near the top of the view, three lines below the edge; *Replace all* is one undo step
- **Line numbers, current-line highlight, indent guides, bracket matching** (an unmatched bracket turns red)
- **Structural errors are underlined** (*Settings ▸ Editor*, on by default): a bracket that never closes, a comment or text that runs to the end of the file, broken JSON or XML, a section heading without its closing bracket, a tab after spaces in Python or YAML indentation. Each finding also gets a red dot in the overview column, and the status bar names it
  - Only things that can be proven wrong **from the file alone** are reported - never a guess. Whether a function or an include exists is something the editor cannot tell you; that would need a compiler (see [LIMITATIONS.md](LIMITATIONS.md))
  - Plain text and Markdown are not checked, and HTML is not checked for structure - `<br>` and `<li>` are allowed to stay open there
- **Overview column** on the right: the whole file in miniature, one row per line. Drag its frame like a scroll bar over the whole height (top = start, bottom = end, the frame stays under the pointer), or click beside it to bring that line to the middle of the view. The button switches it for its own pane only and opens instantly; the text keeps its strip free, so nothing hides under it, and gets the full width back when it closes (on a large file after one short re-wrap, the line at the top stays); *Settings ▸ Editor* sets the default for new panes
- **Smooth scrolling**: on the software renderer the editor draws its visible text itself, about six times less drawing work per frame on a 20,000-line file than Qt's text view; with OpenGL and Vulkan, Qt draws the text and the editor keeps a reserve of text above and below the view, so a 20,000-line file scrolls with about half the CPU and the lines at both edges are always complete
- **Line wrap** on screen only (*Settings ▸ Editor*); a wrapped line keeps one line number; the text re-wraps while you resize, also on large files (the rest of the file follows in small steps in the background, and typing, undo or folding meanwhile touch only their own lines), keeping the line at the top; without wrap, Shift+wheel (down = left) and the cursor keys scroll sideways to the end of the longest line
- **Tab width 2 to 8**; the Tab key inserts spaces by default
- **Status bar**: line, column, language, encoding
- **Own colour themes**, separate from the app theme: Nightfall, Paper, Nordic Green and Custom, saveable as JSON
- **Arabic and Japanese text** display correctly thanks to font fallback
- **Export as PDF** (*Document ▸ Save as PDF*): written next to the file, never overwriting an existing PDF
  - A4, 10 pt monospace, 20 mm margins, page count at the bottom; long lines wrap, indentation stays
  - *Printer-friendly* (default): your chosen text colour on white. The colour can be set per file
  - *As shown*: background and syntax colours of the editor theme
  - Portrait or landscape; all pages, a range, or **single pages picked from small page previews** - the corner button opens a large view to choose in. The order you pick is the order in the PDF
  - The text in the PDF can be selected and searched
- Files over 8 MB open read-only (see [LIMITATIONS.md](LIMITATIONS.md))

---

## Markdown Viewer
- `.md` / `.markdown` open **formatted**: headings, lists (also nested and numbered, with muted bullets and numbers), task lists (an empty box, or a filled box with a tick when done; a click on the box ticks or unticks it and saves that one character in the file at once, the PDF export draws the same boxes), tables with column alignment, quotes (a tinted box with a bar on the left; `> [!info]`, `[!tip]` and other callouts with a small label in the accent colour and their title in bold on its own line), links, images, footnotes, definition lists (a bold term with its indented definitions), `<progress>` bars with their percentage and horizontal lines; table lines and code frames are equally thick at every display scale and keep still while scrolling; the app draws only the text, code frames and table lines near the visible part itself, so even a 750 KB file needs about 60 MB of memory, and scrolling into a table with thousands of cells runs as smoothly as plain text, also in software graphics mode
- **Code blocks** look like a terminal window, with rounded corners, the language in the title bar and a **copy button** at the top right; the code is coloured like in the text editor, e.g. C, assembly, shell or Python; a selection can start inside a code block and continue past it
- **Math formulas** are drawn like in a LaTeX document: `$…$` or `\(…\)` inside a sentence (sitting on the text's baseline, in the colour of the text, heading or link around them), `$$…$$`, `\[…\]` or a ```` ```math ```` block centred on their own line. Fractions, roots, sub- and superscripts, sums, products, integrals and limits (above and below in a centred formula), Greek letters, arrows, relations and about 200 symbols, brackets that grow with their content (`\left( … \right)`, `\big` …), matrices (`matrix`, `pmatrix`, `bmatrix`, `vmatrix` …), `cases`, `aligned`, accents (`\hat`, `\vec`, `\bar`, `\overline` …), `\text{…}`, `\mathbb{R}`, `\mathcal{L}` and `\boxed`. A maths font of the system is used when there is one (STIX Two Math, Cambria Math, Noto Sans Math …); *Save as PDF* draws the formulas as sharp vector graphics. `$5 and $10` stays plain text.
- **Mermaid flowcharts** (a ```` ```mermaid ```` block starting with `flowchart` or `graph`) are drawn as a diagram: boxes in all common shapes, arrows with labels, solid, dotted and thick lines, groups (`subgraph`) as framed areas with their title, all four directions; two line styles in *Settings ▸ View ▸ Markdown: diagrams*: clean (straight lines with right angles) or natural (curves, straight where two boxes line up); labels sit beside their line, `<b>`/`<strong>` and `<i>`/`<em>` in any label are drawn bold and italic, `<br>` breaks the line, decisions (`{…}`) are boxes with an accent frame; colours follow the text editor's profile; a wide diagram shrinks to the text width only down to three quarters of its size, a wider one (a long left-to-right chain) shows a readable part that can be dragged sideways; `Ctrl+wheel` over a diagram zooms it around the pointer, from the whole diagram up to about one and a half boxes across the width, its frame using the whole width of the panel (beside the table of contents, wider than the text; inside a list or quote as wide as its line) and growing in height right after the first zoomed frame (the spot under the pointer stays where it is); while you drag the split-screen divider a diagram resizes along with the text; and *Save as PDF* draws it whole as sharp vector graphics. Mermaid files (`.mmd`) open the same way: every diagram of the file (separated by `---`) is drawn one below the other, a `title:` becomes a heading, and the raw text shows Mermaid with its own colours and folding of `subgraph` ... `end`; a `.mmd` file without a diagram (MultiMarkdown) opens as Markdown. **Mermaid sequence diagrams** (`sequenceDiagram`) are drawn too: participants and actors (a drawn stick figure) at the top and again at the bottom, all message arrows (solid/dotted, filled, open, cross, both ends), messages to oneself as a loop, `alt`/`else`, `opt`, `loop`, `par`/`and`, `critical`/`option`, `break` and `rect` frames with their titles, notes left of, right of or over participants, activation bars (`activate`/`deactivate` or `+`/`-` on an arrow, nested ones step to the right), `autonumber` and `title`; both line styles apply to the loops and frame corners, messages stay straight. **Mermaid state diagrams** (`stateDiagram`, `stateDiagram-v2`) are drawn like flowcharts: states as rounded boxes with their descriptions, `[*]` as a start dot and an end ring, labelled transitions, composite states (`state X { … }`) as framed areas with their own start and end, `<<choice>>` as a small diamond, `<<fork>>`/`<<join>>` as bars, notes as tinted boxes on a dotted line, and `direction`. **Mermaid git graphs** (`gitGraph`, also `TB:`/`BT:`) show each branch as a lane with its name, commits as dots (merges as rings, `REVERSE` crossed, `HIGHLIGHT` square, cherry-picks hollow with a dotted line from their source), commit ids and tags, branch-offs and merges as bends between the lanes, each branch in its own colour derived from the editor's accent; `order:` sorts the lanes. **Mermaid mindmaps** (`mindmap`) grow from the root to both sides, every main branch in its own colour, with plain text on a line or the shapes `[ ]`, `( )`, `(( ))`, `)) ((` (bang), `) (` (cloud) and `{{ }}`. Other Mermaid diagram types, or a diagram with a mistake, stay a code block
- **Tables** in two styles, chosen under *Settings ▸ View ▸ Markdown: tables*: *slim* (default; header in small grey capitals with a tinted rule under it, thin lines between rows, no vertical lines) or *full* (complete grid with a bold header on a shaded band); an open file switches without reopening, and the PDF export follows the choice
- **Expandable boxes** (`<details>`): a tinted box with its title in bold (the `<summary>`, or *Details* without one) stays folded until you click it and folds again on the next click; `<details open>` starts unfolded; the box can sit on one line (`<details><summary>SON</summary>hello</details>` shows *SON* and unfolds to *hello*) or span many lines with lists, code and nested boxes inside, and only what stands between the tags is folded
- A metadata block at the top of the file (front matter between `---` lines) appears as label and value rows above a thin line; lists and single words in it are shown as labels
- Resizing a large document (window edge or split divider): the formatted view re-wraps what you see in every frame while you drag, tables included, and lays out the rest in the background, with the same line at the top; the editable view re-wraps what you see at every step too and lays out the rest in steps; small files re-wrap live
- The button at the top right, or the **Document** menu, switches to the **editable text** and back; both stay at the same place in the file, changes appear as soon as you switch back, and undo keeps working in the text
- Links jump to headings in the same file, open other files, or open web addresses in the browser
- **On this page**: when the window is wide enough, a table of contents of all heading levels (1 to 6, deeper ones indented) sits right of the text; it marks the section you are reading, jumps on a click and scrolls on its own when it is longer than the window. The column is headed by the file's title (its only level-1 heading) or *On this page*; the gap to the text widens gradually up to twice its size in wide windows. The text moves left to make room; in a narrow window or half of the split screen it stays away
- Text can be selected and copied; all colours, the table of contents and the boxes included, follow the text editor's colour profile and change with it while the file is open
- **Save as PDF** (*Document ▸ Save as PDF*), the same window as for text:
  - *As shown*: exactly like the view, including the terminal-style code blocks and the colours
  - *Printer-friendly*: white paper, black and grey only; code blocks get a thin frame instead of a dark area, which saves ink
  - Portrait or landscape; all pages, a range or single pages picked from previews; open hints are printed open; switching the style while the window is open only prepares the newest choice
  - Links stay clickable in the PDF: web addresses open in the browser, links to headings and footnotes jump to their page

## HTML Viewer
- `.html` / `.htm` open as a **rendered preview**, one click or `Ctrl+R` away from the editable source
- Runs **offline and without scripts**: JavaScript never runs, nothing is loaded from the internet, and a page cannot navigate away from local files
- Tiles show a **design card** built from the page's title and colours
- **Own renderer**, no web engine: nothing is loaded at start-up and no helper processes run
- **Fast and light**: a page opens about five times faster than in the former web engine and follows window resizing live
- **Real page layout**: style sheets with variables and `@media` rules, flexbox, grid, tables, sticky and fixed headers, positioned boxes, transforms, rounded corners (also when one side has its own colour), outlines, numbered lists made with CSS counters, gradients, soft and inset **shadows**, see-through boxes faded as a whole (opacity), background images, inline SVG and pictures
- **Every script**: Arabic and other right-to-left text, Japanese and Chinese, with fallback fonts; web fonts are replaced by installed fonts, nothing is downloaded
- **Works without JavaScript**: links inside the page jump to their target, web links open in the browser, fold-out sections open and close
- **Select, copy and search** like in a browser: mark text with the mouse, copy it or a whole table from the context menu, find words with highlighted hits
- Pages that contain scripts show a note with a button to **open them in the browser**
- **Export as PDF**: as shown or printer-friendly (white paper, no backgrounds or shadows); links stay clickable, table headers repeat on every page, fixed footers appear on every page, and page size and margins set by the page are honoured

---

## CSV and TSV Files

**Reading**
- **Opens as a table**; the raw file is one click or `Ctrl+R` away (table button or *Document* menu). Light on memory: a file with 100,000 rows needs about 70 MB while open
- **Separator and header row are detected** (`;` `,` tab `|`); the footer says what was found
- **Several tables in one file** (separated by blank lines) get one tab each, with an *All* tab showing the whole file
- **Row and column numbers** can be switched on in the top bar
- **Encoding**: UTF-8 or Windows-1252, detected automatically
- Problems such as unclosed quotes are named in the footer with their line number
- **Open `.txt` as a table too** (*Settings ▸ View ▸ Files*, off by default) - only if the file really has columns

**Search, sort, filter**
- **`Ctrl+F`** searches the table and shows the hit count; pressing it again closes the bar and clears the hits. `Aa` matches case, *Cell* only finds exact cell contents. In a file with several tables, the bar names the other tables with hits
- **Click a heading to sort**: ascending, descending, back to file order. Numbers sort as numbers, dates by calendar (`DD.MM.YYYY`, `YYYY-MM-DD` and `DD/MM/YYYY` or `MM/DD/YYYY` as set in the settings)
- **Filter** (button right of *Document*): pick a column or all columns, then type text - or a comparison:
  - numbers: `>200`, `<200`, `>=200`, `<=200`, `100->200`
  - dates: `2025-01-01+` (from that day), `2025-01-01-` (up to that day), `2025-01->2025-04` (January to end of April); a year or month alone counts as a whole
  - the row numbers stay those of the file; the drawn X clears the filter
- **Hide columns** and **freeze the first column** from the heading's right-click menu
- **Format a column** from the same menu: bold, text colour, background colour. Pick from a small palette or choose your own colour; *Clear formatting* takes it back. The formatting belongs to the column, not to single cells, so it stays put when you sort, filter or insert a row. It is kept next to the file and is there again next time
- **Thousands separators** (*Settings ▸ View*, off by default) show `2.000,00` instead of `2000,00`. Display only - the file is untouched, and editing a cell shows the plain value. Numbers without decimals are left alone, so account and document numbers keep their shape
- **Drag the right edge of a heading** to set a column's width: a line shows where the edge will land, and the table re-arranges once you let go. A double click on that edge gives the column back its automatic width. Widths are kept next to the file and are there again next time
- Sorting and filtering never change the file
- **Columns are as wide as their longest entry**, measured in the actual font, so less space is wasted
- **Grid lines like a spreadsheet** (*Settings ▸ View*, off by default): thin lines between all cells instead of alternating darker rows

**Save as PDF** (*Document ▸ Save as PDF*)
- **This table** as shown (sorting, filter, hidden columns, column formatting) or **all tables** of the file, each complete with its title
- *Printer-friendly*: black on white with thin grey lines, a light grey header row and right-aligned numbers, like a spreadsheet print; column colours become light greys
- *As shown*: the colours of the view
- The header row repeats on every page. A table that is too wide is first shrunk (down to about 6 pt) and otherwise continues on further pages
- Portrait or landscape; all pages, a range or single pages picked from previews

**Formulas**
- **A cell that starts with `=` is calculated** and shows its result: `=A1+B2`, `=SUM(D1:D9)`, `=IF(B1>2;"expensive";"cheap")`. Columns are lettered A, B, C in the top bar, rows are numbered - the same grid a spreadsheet uses
- **The file keeps the formula, not the number.** Open the same file in a spreadsheet and it calculates the same thing. Editing a cell (`F2`) shows the formula again; a small corner mark and a count in the footer show which cells are calculated
- **Names work in English and German** (`SUM` or `SUMME`, `IF` or `WENN`) whatever language the app is set to, so a file reads the same everywhere. Available: sum, product, average, min, max, count, round, absolute, integer, square root, power, remainder, if, and, or, not, join, length, upper, lower, trim, left, right, mid, value
- **Examples to look up** in *Settings ▸ General ▸ Formulas in tables*: a small sample table is shown, and next to each formula what it gives on exactly that table
- **Search, sort and filter use the result**, not the formula text
- Mistakes stay visible in the cell as `#REF!`, `#DIV/0!`, `#NAME?`, `#VALUE!`, `#CYCLE!` or `#SYNTAX!` - nothing is silently dropped

**Editing**
- **A click marks a cell** (for showing someone something); **double click or `F2` edits it**. `Enter` confirms and moves down, `Tab` moves right, `Esc` cancels
- **Insert and delete rows and columns**, rename columns - from the right-click menu
- **Select a block**: hold `Shift` and click another cell, or hold `Shift` and use the arrow keys, `Page up/down`, `Home` or `End`. `Ctrl+C` then copies the whole block, ready to paste into a spreadsheet; `Esc` clears it
- **Paste a block** from a spreadsheet with `Ctrl+V`; copy a cell with `Ctrl+C`, a row with `Ctrl+Shift+C`
- **Undo and redo** with `Ctrl+Z` / `Ctrl+Y`, also after saving
- **Saves like the text editor**; `Ctrl+S` confirms with a short *Saved*
- **Only changed lines change in the file** - quoting, line endings and encoding stay as they were. Values are never reformatted (`1,00` stays `1,00`)
- **A file changed elsewhere is never overwritten**: you can save a copy (`<name>_edited.<ext>`) or reload

---

## DATEV Files (booking batches)
- **Recognised by content** (`"EXTF";` / `"DTVF";` at the start), whether named `.csv` or `.txt`
- **Header summary** on top (format, version, creation time); all header fields fold out below
- **Bookings as a table**, showing only the columns that contain data; one click shows all 125. `Ctrl+R` switches to the raw file and back
- **Totals in the footer**: number of bookings, debit, credit and difference - red when they do not balance. With a filter on, the totals cover only the filtered bookings
- **Search, sort, filter, hide columns, set column widths and copy a block** work as in the CSV view
- Works with reduced exports too, as columns are found by their names
- **Column formatting and thousands separators** work here too
- **Read-only**: the app never writes into a bookkeeping file. Column widths and formatting you set are kept in a small separate file next to it (`<name>.mgedit`)

---

## Search
Every search box - gallery, text editor, PDF, DOCX - follows the same rule:
- **What you type is always searched as plain text.**
- **If it also works as a pattern (regular expression), it is searched as a pattern too**, and both results are combined. `\d{4}` finds every four-digit number *and* the literal text `\d{4}`
- A half-typed pattern is not an error; the plain search simply continues
- **Replacing always inserts plain text**
- *Settings ▸ General* lists the pattern characters with examples

Most useful: `.` any character · `\d` a digit · `[abc]` one of these · `*` any number
of times · `{4}` exactly four times · `^` line start · `$` line end · `a|b` either ·
`\.` a real dot.

---

## Tags & Categories
- **Tags** per folder, freely named, with colours
- **Categories** in a tree, holding tags; colours can be passed down
- **Side panel** with all tags as chips and the category tree, each with its own search field; headings and its small windows (new tag, rename, add tag, delete) look like the Settings window
- **Gallery search** next to the *Filter* button: filters by name, file name and tags as you type, once you pause for a moment (clearing is instant)
- **Filter modes**: OR, AND, ONLY, INCLUSIVE, combined with the media type
- **Sorting** (inside the *Filter* button): date, name, tags or file size
- **Assign tags** from a file's right-click menu, with *+ New…* to create one on the spot
- **Drag and drop**: drop files on a tag or category to assign them; drag tags between categories; in compact mode (`Alt+S`) drag categories into each other
- **Group mode and Add-to-tag mode** (right-click a tag): tag many files quickly with a click each, then *Done*
- **Converter** (*Settings ▸ Labeling*, next to tags and categories in one tab with three foldable blocks): turn tags into categories and back - the files come along
- **Deleting a tag** also removes it in all subfolders (switchable in *Settings ▸ Labeling ▸ Tags*)
- **Undo and redo** in a bar at the bottom of the panel, covering every tag and category change (up to 20 steps). Each side shows a short mark of what the button would do, for example `T:holiday` for a tag or `+3 T:holiday` for an assignment to three files, coloured green (added), red (deleted), blue (moved) or yellow (renamed). Hover for the full text
- Each half of a split window shows the tags of its own folder

---

## PDF Viewer
- Pages with a thumbnail sidebar that stays light on memory even for books with a thousand pages; smooth zoom (Ctrl + mouse wheel or touchpad, + / -) in even 15 % steps that stays fluid with many notes, whose text keeps its place, size and line breaks at every zoom; afterwards the pages in view turn sharp first; fit page, fit width
- **Select and copy text** like in a browser, marked as one even bar per line; `Ctrl+A` selects the text of every page
- **Search** (`Ctrl+F`) with hits highlighted on the page
- **Embedded audio and video** play in place; a panel lists the page's audio clips
- **Links** stay as the document shows them and get a light tint and a hand cursor only when you point at them. Web links open in the browser, links inside the document jump to their page, and links to a file next to the PDF open that file

## PDF Page Extraction
- **From an open PDF**: right-click a page ▸ *Extract page* or *Extract multiple pages…*
- **From the whole folder**: the *Extract* button collects all PDFs, and you pick pages from several files into one new PDF
- **Workbench**: PDF list on the left, pages on the right, and a slim bar at the bottom (as high as the *Extract* button) whose chips - mini page, position, page number - give the order of the new file; drag to reorder, drag out to remove; the *Extract* button sits at the right end of that bar, and `Enter` does the same (also in the name popup). `Ctrl` + hover shows a large preview. The dialog looks like the Settings window, with a round X at the top right
- **Lossless**: pages are copied as they are - text, fonts and vector graphics stay intact, also from modern PDFs with a damaged cross-reference stream. Only files that cannot be copied (for example encrypted ones) become image pages
- The suggested file name is in the app's language (*Report - Page 2*, *Bericht - Seite 2*); existing files are never overwritten

## PDF Editor
Notes, drawings, highlights, redactions and form values are stored in a small
file next to the PDF (`<name>.mgedit`) and stay editable. **Export** writes a
new copy; the original is not touched.

**Page changes are the exception**: moving, rotating, removing and inserting
pages change the PDF directly. `Ctrl+Z` undoes them while the file is open.

- **Notes and drawings**: text boxes with full formatting, pen, arrow, rectangle, ellipse. Move, resize, copy, cut, delete, undo. `Alt+Q` hides them all
- **Notes are see-through by default**, so the page shows through. The paper colour in the panel decides the rest: any colour with any opacity (for example `#ffffffff` opaque white, `#00ffffff` see-through), and the choice stays after reopening
- **Select several notes**: drag a frame on an empty spot of the page (starting on text still selects text), or `Ctrl`+click notes one by one; `Ctrl`+drag adds to the selection. `Delete`, `Ctrl+C`, `Ctrl+X` act on all of them in one undo step
- **Paste at the mouse pointer**: `Ctrl+V` puts the copied notes where the pointer is, keeping their size, text and spacing; with the pointer off the page they land slightly offset next to the original
- **Text tool**: a click places a box and you type right away; clicking an existing box with the text tool opens it for typing. The small switch in the lower part of the *T* button decides what comes next: off (default) returns to the select tool after the box, on keeps the text tool for more boxes
- **The text tool fits the page**: a click on a blank (`______`) puts the note exactly on it; a click into a table cell or an answer frame covers exactly that cell, and the text starts where the column's printed text starts, in the same font size and on the same line; a click behind the end of a line continues it; a click into empty space lands on the next line of the page's line spacing. The typed text sits on the printed baseline, no adjusting needed
- New notes take over the last style; notes snap to text lines and can be dragged across pages: hold the note and scroll with the wheel, it stays visible and under the pointer
- **Linked text boxes**: text flows from one box into the next
- **Replace text**: a box snaps onto a line and comes pre-filled with the existing text
- **Edit text**: type directly into the page's own text - it stays sharp and searchable
- **Highlight, underline, strike through**: drag across the text; the mark follows the lines
- **Black out text**: the covered text is really removed from the exported file, not just hidden. The app checks the result; where removal is impossible (for example over images), the page is exported as an image
- **Make a scanned PDF searchable** (*Document* menu, needs Tesseract): recognised words are written into the file as invisible text, so it can be searched and copied in any PDF reader; once a document has this text, the entry is greyed out
- **Fill in forms**: text fields, check boxes, radio buttons and lists; values are saved into a new copy
- **Annotations from other programs** become editable notes
- **Signatures and stamps**: place a PNG or JPEG; it always keeps its proportions
- **Pages**: insert blank pages, insert pages from another PDF, rotate, remove, reorder by dragging thumbnails; if a change cannot be written, the PDF stays as it was and a backup is kept
- **Export**: lossless where possible (the original page content stays unchanged), otherwise as images - a setting. You are told when the image route is taken
- **Tracked changes**: with *Record* on, new and deleted annotations count as changes you can accept or reject, one by one or all at once. An export shows a note waiting to be deleted with a thin, see-through red frame and a line through it, so what lies underneath stays readable
- The formatting panel sits on the right or as a ribbon at the top

## Image Editor
- Opens from the **Edit** button in the image viewer; the original is never changed
- **Text notes and drawings** with the same tools and formatting as the PDF editor, including tracked changes (the export marks pending deletions in see-through red). The panel on top looks and works like the PDF editor's, with text, paper, outline and fill colours
- Text notes work like PDF notes: see-through by default, paper colour and opacity are your choice and stay after reopening; the switch in the lower part of the *T* button is shared with the PDF editor: off (default) returns to the select tool after a new note, on keeps the text tool for the next click
- Notes are saved next to the image (`<image>.mgedit`)
- **Zooming stays responsive with many notes**: drawings are not redrawn while the wheel turns, only once 0.15 s after it stops (until then they are shown slightly blurred); text notes use no extra memory when zoomed in
- **Export** writes a new image with the notes drawn in, in the same format (JPG stays JPG, PNG stays PNG)

## DOCX Editor
- **Opens Word files as real pages**, with the page size, margins and columns of the document. Page breaks fall where Word puts them
- **Changes only what you edit**; everything else in the file stays byte for byte. If the file cannot be read safely, editing is refused
- **Text**: typing, selection, paragraphs, line breaks (`Shift+Enter`), undo and redo
- **Formatting**: font, size, bold, italic, underline, colour, alignment, spacing, bulleted and numbered lists
- **Styles**: the document's own paragraph styles; *Heading 1-3* are always available and Word recognises them
- **Copy and paste keep formatting**, also into Word, LibreOffice or a browser
- **Tables**: insert, type in cells, add or remove rows and columns, set column widths in millimetres, copy, cut and paste whole tables. Long tables continue on the next page; text can run beside narrow tables
- **Pictures**: insert from the document's folder, from a file or with `Ctrl+V`; resize with handles or in millimetres; place in line or with text wrapped around, and drag freely
- **Signatures and stamps** as freely placed pictures
- **PDF pages as pictures**, chosen in the same screen as page extraction
- **Table of contents** from the headings, on its own page; Word updates the page numbers
- **Page thumbnails** in a sidebar
- **Margin rulers** at the top and right: drag to change the margins; Word shows the same. The reset button restores 2.5 cm
- **Tracked changes from Word** are shown and can be accepted or rejected
- **Spell checking** with suggestions (needs Hunspell); corrected words lose their underline by themselves. Underlines never appear in the PDF
- **Find and replace** (`Ctrl+F`)
- **Saving**: directly into the file (automatically, with a temporary `.bak` backup), or as a copy `<name>_edited.docx` - a setting
- **Export to PDF**: exactly the pages the editor shows, with selectable text. An optional page number can sit left, centre or right
- **New Word documents** from the gallery's **+** button
- Tables inside table cells are shown as placeholders and kept unchanged

---

## Live Transliteration
- **Off until you switch it on**: tick *Show the switch in the toolbars* in *Settings ▸ Editor*. Without it no toolbar carries the button, and nothing is transliterated
- Type Latin letters and get **Arabic (with vowel marks)** or **Japanese (Hiragana/Katakana)** as you type
- Works in the text editor, the HTML source and PDF notes - and in the **search fields** of the gallery, tables, the text editor and PDFs
- Handles the Arabic article, doubled consonants and word endings
- The mapping tables can be edited in *Settings ▸ Editor*

---

## Audio Player Mode (`Alt+A`)
- **Turns a gallery half into a music player**: only playable files are shown (videos too, if switched on in *Settings ▸ Audio*). Leaving the mode restores your filter
- **Player bar** with previous, play/pause, next, progress, shuffle, repeat, equalizer and volume. While you drag the progress bar it shows the target time; the music jumps there when you let go
- **Full player view** (double click): large controls and the **playlist** on the right
- **The visible list is the playlist** - filtered and searched as the gallery shows it, and the tiles stand in playlist order while the mode is on
- **Put the tracks in your own order**: each row has a grip on the left; drag it to move the track. A line shows where it will land, and the list re-arranges once you let go. *Reset order* in the playlist header goes back to the gallery's order
- **Your order survives a restart** (*Settings ▸ Audio*, on by default). It is kept in a small file next to the media (`<Folder>.mgal`) and looks after itself: a new track joins the end, a deleted one drops out. Switch it off and the order only applies to the current session
- **Shuffle and your own order are separate**: while shuffle is on it replaces your order instead of changing it. Dragging then only rearranges the current shuffle, for this session
- `Space` plays and pauses, `<-` / `->` change tracks; *previous* returns to what you actually heard
- **Shuffle** without repeats; **repeat** off, one or all
- **Gapless**: the next track starts without a pause
- **Title, artist and cover** are read from the file and shown in the player, the queue and on the tile
- **Fast jumping** in long MP3, AAC, AC-3 and MKV files
- Playback continues while you look at other files, and each half remembers its mode across restarts
- **10-band equalizer** (31 Hz to 16 kHz, ±12 dB) with preamp. Bands add up instead of amplifying each other, which avoids most distortion
- **Prevent clipping** (on by default): a limiter at the end that lowers only the parts that would distort. The preamp is never changed by it
- **Noise reduction** with a strength slider: lowers background hiss (up to about 29 dB) and leaves normal music untouched. At 0 the sound passes unchanged
- **Presets**: five built in, your own added; save or overwrite from the equalizer. Delete, reorder and restore built-ins in *Settings ▸ Audio*
- **Save a video's sound** (right-click a video, the queue, or the *Document* menu): the sound is copied without conversion, so there is no quality loss
  - MP4, M4V and MOV become `.m4a`; MKV, WEBM and MKA become `.opus`, `.ogg`, `.ac3`, `.eac3`, `.mp3` or `.aac` depending on the sound format
  - A video with several sound tracks asks which one (language, codec, channels)
  - The new file takes over the video's tags and can be added to the queue (*Settings ▸ Audio*)
  - Existing files are never overwritten

---

## Playback & Interface
- **Video**: built-in player or an external one. A video jumps when you let go of the progress bar. On Linux the processor decodes videos, so a faulty graphics driver cannot freeze the app. In software graphics mode the app draws the picture itself (Qt's video output shows only black there), at about 20 % of one processor core more than OpenGL for a Full HD video
- **Mono play** (on by default): starting playback in one half pauses the other
- **Continuous play** in fullscreen (on by default, *Settings ▸ General*): when a video ends, the next video from the same folder starts; audio follows audio. Subfolders are not included
  - Gallery order by default; with the dice on, files are shuffled and each plays once per round
  - **Repeat** button in the control bar: off, this file, or the whole folder. Each open file keeps its own and starts with repeat off
- **Seek step** for `->` / `<-` in fullscreen video: 1 to 600 seconds (*Settings ▸ General*)
- **Language**: English or German, switchable at runtime
- **Graphics**: Vulkan, OpenGL or software. If a mode does not reach its first frame, the app falls back to a safer one on the next start and Settings names the mode that failed; closing the app early never counts as a failure. In software mode the gallery skips image smoothing only while it scrolls (about a third more frames at half the CPU), at rest it looks the same. On Linux laptops with two graphics chips it loads only the driver it actually draws with (about 70 MB less memory)
  - **Frame rate** (*Settings ▸ General*): motion in software mode, and with Vulkan on Wayland, advances on the screen's own frame signal, one equal step per frame at the refresh rate of the screen the window is on, also after moving it to another screen; input shows up in the next frame (about 2-4 ms after a wheel notch on a fast machine). By hand only rates that divide the screen rate evenly (144 Hz: 24, 36, 48, 72, 144; 60 Hz: 20, 30, 60), so a lower rate shows every second or third frame without an uneven rhythm; while something moves at a lower rate, thumbnails and PDF pages that finish loading join the next regular frame (at most one frame later) instead of adding frames in between, while input and video are never held back; a stored rate that does not fit a new screen runs as the next lower one and the setting shows it, the stored value stays for the old screen. Fewer frames cost less processor while moving, at rest the app draws nothing. *Automatic* (the screen's rate) is the default; a lower rate only runs when you choose it, and a chosen rate applies to both modes. OpenGL, and Vulkan outside Wayland, always follow the screen
  - **Scroll speed** (*Settings ▸ View*): five steps from 0.5x to 3x for mouse wheel and touchpad in every view: gallery, PDF, text, code, Markdown, HTML, Word, tables, lists and settings (2x is the default). Zooming with `Ctrl`+wheel and the keyboard keep their steps
- **Keyboard shortcut overview** in *Settings ▸ General*
- Shortcuts only act where they belong - in a split window only in the active half, and with several files open only in the one clicked last, also when the click lands in its text or page; the keyboard follows that click, so a text editor in the other half no longer keeps `Ctrl+C`
- **The app's own file chooser**, in the app's colours, with places, path, filter and hidden files
- **Linux desktop integration** (after `sudo cmake --install build`): MediaGallery appears in the application menu with its own icon - a large G with a small M - and under *Open with* for every file type it opens and for folders
  - Opening a file shows its folder in the gallery with the file in fullscreen; opening a folder shows that folder
  - Also works from the command line: `MediaGallery <file or folder>`
- **macOS desktop integration** (after `cmake --install build`, which copies the app to `/Applications`): the same drawn logo in the Dock, in Finder and on the window, and MediaGallery under *Open With* for images, audio, video, PDF, Word and text files and for folders
  - Opening a file or dropping it on the Dock icon shows its folder in the gallery with the file in fullscreen; a folder shows that folder - also when the app is already running, then in the active half
  - Other apps stay the default for the file types they already open; MediaGallery becomes the default only where no other app opens a type (for example `.mkv`)
- Bars that do not fit a narrow window **scroll sideways** with the mouse wheel
- **Settings groups fold away**, and stay folded after a restart
- **Menus and popups in one style**: rounded panels with a soft shadow, keyboard shortcuts right-aligned, drawn checkboxes and arrows; the filter popup lists its options as plain choice rows under small headings. The shadow is drawn once in advance, so opening a menu costs well under 2 ms extra in software mode

## Colours & Themes (*Settings ▸ Design*)
- **8 interface themes** (Nordic Green, Nordic Dark Green, Dark OLED, Simple in the first row; Ocean Depth, Midnight Rose, Elegant, Custom below) and **4 editor themes** - independent of each other. Each interface theme card shows its name next to three slanted stripes in the theme's main colours, on a lighter card so even black stays visible
- **Custom theme editor** with live preview: backgrounds (solid or gradient), text, borders, accent and glow, tiles, PDF viewer, editor and syntax colours - two columns, each colour with its hex code next to the swatch
  - **Start from any theme**: on a built-in theme the fields show its colours; the first change copies that theme with your change into *Custom* and switches there, the built-in theme stays as it is (this replaces the previous Custom colours). The same for the editor colours
- **Export and import** themes as JSON; a file that is not a theme is refused and your current theme stays
- All icons and controls are drawn by the app itself, so they follow the theme and stay sharp at any display scaling

---

## Files Next to Your Media
- **The app's own files are hidden by default**: the folder file with tags (`<Folder>.mgstore`), the playlist order of a folder (`<Folder>.mgal`), editor notes and table column widths and formatting (`<file>.mgedit`) and DOCX backups (`.bak`)
- **Show all files** (*Settings ▸ View ▸ Files*) shows them - and every other file type, with an extension badge
- **Delete notes or backups** without the file itself: right-click a tile, or *Document* menu for PDFs and images. Goes to the trash; `Ctrl+Z` brings it back. If the file is open, it closes first; with unsaved notes nothing is deleted
- **Look inside the folder file**: open the `.mgstore` to see all tags, categories and assignments in readable form; *Raw* shows the bytes
- **Look inside the editor notes** the same way: open the `.mgedit` next to a PDF, image or table to read what is stored there, or the `.mgal` for the playlist order. All of them are shown for reading only
- Both of these files use the app's own compact format. Files written by older versions still open and are quietly moved to the new form the first time you open them - nothing to do by hand

## Metadata & File Management
- **Date**: set a file's date; it is written to the file itself. *Reset* returns to the creation date
- **Info** (right-click ▸ *Info*): name, type, size, dates and location
- **Create** (the **+** button): new folder, or an empty PDF, HTML, text or Word file, or an empty file with any name
- **Rename** from the right-click menu, or in the header in compact mode (`Alt+S`). Notes and backups are renamed too. In the title bar of an open file, the file stays open under its new name, on Linux and macOS without reloading: position, zoom and undo stay, a video plays on. `Enter` renames, `Esc` discards
- **Drop a folder** on the window to open it
- **The folder file follows the folder** when you rename it, also outside the app

---

## Keyboard Shortcuts

The same list, with every shortcut, is in *Settings ▸ General*.

| Action | Shortcut |
|--------|----------|
| **Gallery** | |
| Open folder | `Ctrl+O` |
| Jump to the search field | `Ctrl+F` |
| Reload / refresh thumbnails | `F5` / `R` |
| Tile size larger / smaller | `Ctrl` with `+` / `-` or mouse wheel |
| Select files / pick a range | `Ctrl`+click / `Shift`+click |
| Select everything shown / clear selection | `Ctrl+A` / `Esc` |
| Copy / paste files | `Ctrl+C` / `Ctrl+V` |
| Delete selected files | `Delete` |
| Undo / redo a file operation | `Ctrl+Z` / `Ctrl+Shift+Z` or `Ctrl+Y` |
| Back out of a subfolder | `Alt+<-` |
| Compact mode (gallery and viewer) | `Alt+S` |
| Cover mode | `B` |
| Audio player mode | `Alt+A` |
| Play / pause, previous / next track (player mode) | `Space`, `<-` / `->` |
| Confirm / cancel a delete question | `Enter` / `Esc` |
| **Viewer** | |
| Open a file | Double click |
| Next / previous file | `->` / `<-` |
| True fullscreen | `F` |
| Seek video forward / back (fullscreen) | `->` / `<-` |
| Back to gallery | `Esc` / `Alt+<-` |
| Edit date | `D` |
| Preview / source (HTML, Markdown, tables) | `Ctrl+R` |
| **Text editor** | |
| Save | `Ctrl+S` |
| Find & replace / next / previous match | `Ctrl+F` / `Enter` / `Shift+Enter` |
| Close search | `Esc` |
| Undo / redo | `Ctrl+Z` / `Ctrl+Shift+Z` or `Ctrl+Y` |
| Indent (writes spaces) | `Tab` |
| Start / end of file | `Ctrl+Home` / `Ctrl+End` |
| Scroll a page (cursor stays) | `Page Up` / `Page Down` |
| **Tables (CSV, TSV, DATEV)** | |
| Mark a cell / remove the mark | Click / `Esc` |
| Edit a cell | Double click / `F2` |
| Confirm and move down / right | `Enter` / `Tab` |
| Move the mark | Arrow keys, `Tab`, `Page Up/Down`, `Home`/`End` |
| Copy cell / row | `Ctrl+C` / `Ctrl+Shift+C` |
| Paste (several cells too) | `Ctrl+V` |
| Undo / redo | `Ctrl+Z` / `Ctrl+Shift+Z` or `Ctrl+Y` |
| Save (with a check) | `Ctrl+S` |
| Search | `Ctrl+F` |
| Sort by a column | Click the heading |
| Column menu | Right-click the heading |
| **PDF and image editor** | |
| Zoom in / out (PDF) | `+` / `-` |
| Search the document (PDF) | `Ctrl+F` |
| Copy text / select the text of all pages (PDF) | `Ctrl+C` / `Ctrl+A` |
| Show / hide notes | `Alt+Q` |
| Delete selected notes | `Delete` |
| Copy / paste note | `Ctrl+C` / `Ctrl+V` |
| Cut notes, paste at the pointer (PDF) | `Ctrl+X` / `Ctrl+V` |
| Add or remove a note from the selection (PDF) | `Ctrl`+click |
| Select notes with a frame (PDF) | drag on an empty spot, `Ctrl`+drag adds |
| Undo / redo | `Ctrl+Z` / `Ctrl+Shift+Z` or `Ctrl+Y` |
| **DOCX editor** | |
| Save | `Ctrl+S` |
| Bold / italic / underline | `Ctrl+B` / `Ctrl+I` / `Ctrl+U` |
| Find & replace | `Ctrl+F` |
| Select all / copy / cut / paste | `Ctrl+A` / `Ctrl+C` / `Ctrl+X` / `Ctrl+V` |
| Line break inside a paragraph | `Shift+Enter` |
| Undo / redo | `Ctrl+Z` / `Ctrl+Shift+Z` or `Ctrl+Y` |

---

## Configuration & Data

Settings are stored the usual way for each system (`QSettings`), including the
equalizer, presets, volume and the last played track.

Tags, tag colours and categories of a folder are kept in **one file next to the
media**:
```
MyPhotos/
├── photo1.jpg
├── photo2.png
└── MyPhotos.mgstore
```

The order you drag in the playlist lives next to the media as well, as
`<Folder>.mgal`. It stores file names, not paths, so moving the whole folder
keeps the order intact.

**MGStorage** is the app's own compact binary format. Every tag and file name is
stored once and then referred to by number, identical tag combinations are stored
once, and numbers take only as many bytes as they need. On a real folder this
turned 3.1 MB of JSON into 245 KB. *Settings ▸ General* explains the format with
an example.

An older `<Folder>.json` is still read and replaced on the next save. The file is
written safely (to a temporary file first), so a crash cannot empty it, and
changes from two windows are merged.

Themes can be exported as JSON and shared:
```json
{
  "name": "My Theme",
  "background": "#0a1216",
  "accent": "#00b4a0",
  "pdfSidebarBg": "#0d1518",
  "sidebarBg": "#121c22"
}
```
