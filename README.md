<p align="center">
  <img src="ClipWatch.png" alt="ClipWatch" width="96">
</p>

<h1 align="center">ClipWatch</h1>

<p align="center">
  A small, fast Windows clipboard viewer: text, code, images and copied files at a glance.
</p>

<p align="center">
  <b>English</b> · <a href="README.de.md">Deutsch</a>
</p>

---

ClipWatch watches the Windows clipboard and shows whatever is on it right now.
You see plain text, source code with syntax highlighting and folding, and images
in their original resolution. For copied files it shows a description: text and
image files show their content, other files their format and properties. It is a
native Win32 application in C++20, with no runtime dependencies and no
installer. You run one EXE.

## Features

### Clipboard content
- **Text and code:** shown in a [Scintilla](https://www.scintilla.org)
  view with line numbers, folding, a minimap (width adjustable by dragging its edge, the print grows with it; scrolls like in VS Code), bracket matching, highlighting of
  the selected word, zoom, and a search bar that supports regular expressions.
  Its line filter (Alt+L) shows only the lines with a match, with the same
  options: match case, whole word, regular expression.
  A status bar shows the caret position, or where the selection starts and
  ends with the number of characters and lines it spans, plus the tab size,
  the language and the zoom (e.g. "Zoom 120%"). Status bar and tab size (1–8,
  default 3) are set in the **View** menu. In the status bar a click on the
  tab size changes it too, a click on the language chooses another one, and a
  click on the zoom offers zoom in/out and 50, 75, 100, 150 and 200 %; a
  double click on the zoom resets it to 100 %.
  **View → Show symbol** makes the invisible visible, as in Notepad++: spaces
  and tabs, line ends (CR, LF, CRLF), non-printing Unicode characters (NBSP,
  zero width space, LRM/RLM, BOM … as small labels), control characters and
  Unicode line ends (hidden when switched off), all of them at once, indent
  guides and the wrap symbol. The choices are remembered.
- **Syntax highlighting with automatic language detection:** JSON/JSONC, XML,
  HTML, C/C++, C#, JavaScript/TypeScript, SQL (T-SQL and ANSI), PowerShell,
  Python, INI, CSV/TSV, Batch, Markdown, YAML, Pascal/Delphi, CSS and Delphi
  forms (DFM/LFM/FMX, with a lexer of its own). The **Language** menu lets you
  override the detected language.
- **Touch, as in a browser:** a finger scrolls the text (with inertia), a tap
  sets the caret, a double tap selects the word. Holding the finger still
  selects the word under it (in the line numbers: the line); moving on extends
  the selection word by word. Two large grippers below the ends of the
  selection adjust it, near the top or bottom edge the text scrolls along. A
  bar above the selection offers **Copy** (plus **Cut** and **Paste** while
  editable), **Select all**, **Line**, **Sentence**, **Paragraph**, the
  **String** or **Element** around it and **…** for the whole context menu.
  A tap on the selection shows or hides the bar; keys, the mouse or a tap
  elsewhere end it. Two fingers zoom the font (pinch), as Ctrl+wheel does;
  the line between them stays under them. Mouse and pen work as before. Select line, sentence and
  paragraph are in the context menu too.
- **Format:** JSON and XML are re-indented and CSV/TSV is shown as a table.
  A single line of plain text with `;`, `|` or `,` separated items, such as
  a `PATH` variable, is shown with one item per line.
  Comments, key order and number formatting stay as they were. Text that is not
  well-formed is shown unchanged.
- **Fold levels:** toolbar buttons 1–5 (Alt+1 … Alt+5) fold every block at one
  nesting depth. The choice is remembered.
- **Base64 encoded PDFs and images:** text that is a PDF, RTF, PNG, JPEG, GIF, BMP,
  WebP, TIFF, icon, HEIF, AVIF or SVG in Base64 (from JSON, XML, a data URI or a log,
  with line breaks, quotes, written-out `\r\n` or `\/` escapes) is shown as the
  document's pages or as the picture. **Ctrl+Shift+F** switches between this
  preview and the text, like the CSV table. **Save clipboard to file** offers
  the decoded file.
- **Rich text:** what Word, WordPad or Outlook copy ("Rich Text Format") is
  shown as pages, laid out on the document's paper size like a print preview,
  with page count and size. Text that is code, CSV or Markdown keeps the code
  view, the table or the Markdown preview, since Visual Studio and Excel put
  RTF there too. **Ctrl+Shift+F**
  shows the plain text; **Save clipboard to file** offers an `.rtf` file.
- **SVG:** clipboard text that is an SVG document (copied from an editor or
  a browser's source view) is shown as the picture above its source.
  **Ctrl+Shift+F** shows the text alone; **Save clipboard to file** offers an
  `.svg` file.
- **Markdown and HTML:** clipboard text detected as Markdown or HTML (or set
  to it in the **Language** menu) is shown as a web page on the whole window,
  with WebView2, the Edge engine built into Windows. Markdown (CommonMark with
  GitHub's tables, task lists, strikethrough and autolinks) looks as on
  GitHub, in the theme's colours: images, HTML blocks such as a centred logo,
  badges and code blocks highlighted like in the code view. HTML is shown as
  it is, on white like in a browser. Scripts do not run, frames and forms are
  not loaded. The text can be selected and copied; **Copy** puts it on the
  clipboard as plain text and as HTML, so Word or Outlook keep the formatting.
  Links open in the browser, **Ctrl+wheel** and **Ctrl++ / Ctrl+-** zoom.
  **Ctrl+Shift+F** shows the source in the code view, as it does when the
  WebView2 runtime is missing; **Save clipboard to file** offers an `.md` or
  `.html` file.
- **Web pages:** with **View > Preview web pages (URLs)** (**Ctrl+Shift+W**)
  switched on, clipboard text that is a single http or https address shows
  that page, loaded like in a browser, with scripts. It is muted, gets no
  downloads and no permissions such as camera or location, and links that
  open a new window go to the default browser. The option is off at first,
  since loading the page contacts the site; it is remembered.
- **Navigating web pages:** while a page is shown (Markdown, HTML or a web
  address), the toolbar shows **Back**, **Forward** and **Reload**, also in
  **View > Navigate web page** and as **Alt+Left**, **Alt+Right** and **F5**
  in the page. The history starts anew with each clipboard content, so Back
  never leads to an earlier one.
- **String literals and XML elements:** **Select string/element content**
  (Ctrl+Shift+A, again for the quotes too) and **Copy string/element content**
  (Ctrl+Shift+C), also in the text view's context menu, take the string the
  caret is in, e.g. a long Base64 value in JSON. The copy appears in another
  window, decoded. In XML and HTML they take the content of the element the
  caret is in (between its tags; a caret in a tag takes that element), quotes
  only in attribute values. Ctrl+Shift+A again selects the element with its
  tags, then the parent's content, and so on up to the root.
- **Copy as Base64** (Ctrl+Shift+B) and **Copy as data URI**: a copied file,
  the clipboard image (as PNG) or decoded Base64 data as one line of Base64.
- **Copy encoded / Copy decoded** (Edit menu and context menus) convert the
  selection, or else the string or XML element the caret is in, and copy the result:
  - **Base64:** the text as UTF-8; decoded back to text (UTF-8, UTF-16 with
    byte order mark or Windows-1252). Decoded binary data is not copied; a
    message names what it is.
  - **JSON string:** escapes `"`, `\` and control characters (`\n`, `\u0001`,
    …), without adding quotes; decoding also takes the literal with its quotes.
  - **URL:** percent encoding of UTF-8, only `A-Z a-z 0-9 - . _ ~` stay;
    decoding also turns `+` into a space.
  - **XML:** `& < > " '` as `&amp; &lt; &gt; &quot; &apos;`; decoding also
    resolves `&#65;`, `&#x41;` and `&nbsp;`, other entities stay.
- **New GUID** (Ctrl+G, Edit menu and tray menu): copies a new GUID. Edit >
  New GUID sets whether it is written with braces `{...}` and in upper or
  lower case; the menu item shows the format.
- **Images:** PNG with real transparency (decoded with WIC), DIB/DIBV5 and
  bitmap. Drag a rectangle to copy a part of the image in full resolution.
  **Ctrl+wheel** zooms around the mouse pointer (5 % to 3200 %, enlarged
  pixels stay sharp squares), **Ctrl++ / Ctrl+-** zoom too while the image
  area has the focus, **Ctrl+0** fits the images to the width again; drag
  with the middle button to move a zoomed image. On a touch screen two
  fingers zoom (pinch) smoothly around the spot between them. SVG is rendered anew at
  each zoom and stays sharp. **Ctrl+R / Ctrl+Shift+R** (View menu, toolbar
  button *Rotate* or the context menu) rotate the image by 90° clockwise /
  counter-clockwise, e.g. a photo taken sideways; copying, Copy as Base64
  and a selected part then use the rotated image.
- **Copied files**, from Explorer, Visual Studio's Solution Explorer or VS Code:
  - Image files are shown, with their dimensions, pixel format, codec and EXIF
    orientation.
  - PDF files show their first pages (5 by default, adjustable under
    **View → Page preview**, up to 20 or off), the page count and the page size.
    They are rendered with the PDF renderer built into Windows.
  - RTF files show their first pages the same way, rendered with the RichEdit
    control built into Windows; with the page preview off, their source.
  - SVG files show the rendered picture (with [lunasvg](https://github.com/sammycage/lunasvg),
    on white, at the document's size), its size and viewBox, and the source
    below it.
  - A single Markdown or HTML file (`.md`, `.markdown`, `.html`, `.htm` ...,
    or text detected as such) is shown as a web page like on the clipboard;
    images with relative paths come from the file's folder. Links to other
    files open them in their program.
  - Text files are detected by their content (BOM, UTF-16 and UTF-8 heuristics)
    and shown with their encoding and line endings.
  - Other files show their type, associated program, MIME type, version
    resource and shell properties. The format is recognized by its signature
    (PE, ELF, ZIP-based formats, WAV, MP4/HEIF…), and the first bytes are shown
    as a hex dump. Shortcuts (`.lnk`) also show their target, arguments, start
    folder, comment, shortcut key, window mode and icon.
  - Folders show how many files and subfolders they contain and their total
    size.
  - Junctions, symbolic links (to files and folders), volume mount points and
    app execution aliases show their link type and target, read from the link
    itself without following it.
  - The shell properties come right below the main table; the contents (folder
    tree, archive tree, PDF pages, hex dump) follow below them.
- **Save clipboard to file** (Ctrl+S) and **Open folder of clipboard files**
  (Ctrl+E).

### Explorer
- **View → Explorer** (Ctrl+Shift+E, or the **Explorer** button in the
  toolbar) opens a tree of folders and ZIP archives, like the explorer of
  Visual Studio Code. Its roots are the folders and archives copied last
  (a clipboard change with at least one folder or archive replaces them),
  folders dropped onto it, or chosen with **Open folder…** in its context
  menu; they are kept for the next start. If a file is on the clipboard
  when the explorer opens, it is selected in the tree, and its folder
  becomes the root if it is not below one, unless you chose the roots
  yourself (Open folder, dropped) since ClipWatch started.
- Folders and archives open on demand. **ZIP archives** (also docx, xlsx,
  jar, nupkg, …) open like folders; their entries are read without unpacking
  the archive.
- **Filter** for file names and **search** in the files' text, each with
  the toggles of the find bar: **Aa** match case, **W** whole word (search),
  **.\*** regular expression (ECMAScript). The filter takes **wildcards** as
  in Explorer (`*.cpp; *.h`; without wildcards any name containing the
  text), the search plain text, unless **.\*** is on. Alt+C, Alt+W, Alt+R in
  the field switch them. The tree then shows only what matches, opened up
  to it; the search lists the matching lines below each file with the match
  highlighted. **☰** in the filter's row (Alt+L) lists the files found
  flat, without their folders, each with its folder in grey. Both
  run in the background and also look into archives. The status line counts
  files and lines, or shows the error of an expression.
- What is selected is shown in the main window **as if it had been copied
  in Explorer**: a file with its text, picture or properties, a folder with
  its tree, several with Ctrl or Shift held. Entries of archives are
  unpacked into a temporary folder for that. A line of the search shows its
  file with the match selected. The window pauses, as with Copy. **Ctrl+F**
  in the tree opens the find bar of the file shown; with no text shown it
  goes to the explorer's search field.
- **Ctrl+C** puts the selection on the clipboard as files, ready to be
  pasted in Explorer. The context menu also copies the path, shows the item
  in File Explorer, removes a root and reads the tree again (F5).

### Docks
- The explorer, the XPath filter and the translation are **tool windows** that dock to an
  edge of the main window (left, top, right, bottom) or float in a window
  of their own. Tools docked to the same edge share it as **tabs at the
  bottom**, as in Visual Studio; dragging a tab out of the strip makes it
  float, a middle click closes it.
- **View → Docks** switches the edges off and on, as the side bar and panel
  toggles of Visual Studio Code: **Left** (Ctrl+B), **Top**, **Right**
  (Ctrl+Alt+B) and **Bottom** (Ctrl+J), also the three buttons at the end
  of the toolbar. A switched off edge keeps its tools open; an empty edge
  opens the tool that was there last.

### XPath filter
- **Edit → XPath filter** (Ctrl+Shift+Q, or the **XPath** button in the
  toolbar) opens a pane that filters the window's text with **XPath 3.1**.
  The result is shown in a code view of its own (highlighting, folding,
  search) and updates while you type. The filter follows its window: new
  clipboard text is filtered right away.
- **Docking**, as the panels of Visual Studio Code: the pane is docked to
  the right of the text at first, below the toolbar, with a splitter to
  size it. The buttons in its header dock it **left**, at the **bottom** or
  **right**, let it **float** in a window of its own, or close it; a right
  click on the header also offers **top**, a double click switches between
  docked and floating. Dragging the header pulls the pane out into a
  floating window; moving a floating window near an edge of the main window
  shows where it docks when released (hold Ctrl to keep it floating). Also
  in **Edit → XPath filter position**. Edge, size and the floating window's
  place are kept for the next time. Docked to an edge that already holds the
  explorer, both share it as tabs (see Docks).
- Ctrl+Shift+Q opens the filter, puts the focus into it, and closes it
  when it has the focus already. While the focus is in the filter, the
  shortcuts act on its result (Ctrl+C, Ctrl+F, Alt+1..9, Ctrl+W closes
  the filter). Escape in the expression gives the focus back to the text;
  a floating filter closes.
- **Input:** *Auto* takes XML or JSON from the content; *XML*, *JSON* and
  *Text* force it.

  | Input | Context item | Example |
  |---|---|---|
  | XML | the document node | `//book[price > 10]/title` |
  | JSON | the parsed value (map, array), as `parse-json` gives it | `?store?book?*[?price > 10]?title` |
  | Text | the text as one string | `tokenize(., '\r?\n')[contains(., 'ERROR')]` |

- Prefixes declared on the root element can be used as they are. With
  **Any ns** an unprefixed name such as `book` also matches elements in a
  namespace, so a default namespace needs no prefix.
- Nodes are shown as indented XML, maps and arrays as indented JSON,
  attributes as `name="value"`, other values as their string. The status line
  shows the number of items and the time, or the error of the expression.
  Errors keep the last result on the screen.
- **Edit → XPath of element to filter** (Ctrl+Shift+X, also in the context
  menu of the text) puts the path of the XML element or JSON value at the
  caret into the filter, which opens if needed: `/catalog/book[2]/title`,
  with `/@id` on an attribute; for JSON `?store?book?2?title` (arrays count
  from 1, other keys as `?("first name")`). A position only where siblings
  share the name.
- **Ctrl+Space** lists what may come at the caret: the names of elements,
  attributes or JSON keys of the text that fit there (after `//book/` the
  children and attributes of `book` and functions such as `name()`, after `?store?` the keys of `store`),
  axes, functions, operators after a complete operand, types after
  `cast as`. Typing narrows the list, Enter or Tab inserts, Escape closes;
  a single match is inserted at once.
- **Enter** keeps the expression in the list (Alt+Down, the last 25).
  **Ctrl+C** copies the selection, or the whole result without one; like
  any copy in ClipWatch, the source window pauses and another window shows
  the copy.
- Uses [SaxonC-HE](https://www.saxonica.com/saxon-c/index.xml) 13 (x64
  only). Its core, `saxonc-core-he.dll` (about 100 MB), is loaded with the
  first query; without it ClipWatch runs as before and the filter window
  says what is missing.

### Translation with Claude
- **Edit → Translate with Claude** (Ctrl+Shift+T, also in the context menu
  of the text) sends the **selection**, or the **whole text** if nothing is
  selected, to Claude (Anthropic's Messages API) and shows the translation
  in a pane docked **beside the text**, on the right at first; like the
  other tools it docks to any edge or floats.
- **Scrolls with the original**: Claude is asked to keep the lines, so
  line *n* of the translation is line *n* of the text. Scrolling either
  side scrolls the other to the same line, also within wrapped lines. Should
  the line counts differ, the lines are mapped proportionally. The
  translation wraps long lines as the text does (View → Word wrap).
- **Selects with the original**: selecting lines (a paragraph) on one side
  selects the matching lines on the other; a click puts the caret on the
  matching line. Once the window shows another text, the translation stops
  following and says so; when the text is back, it follows again.
- **Target language** at the top of the pane: a list of common languages,
  or type any other (*Swiss German*, *Plain English*, ...). The choice is
  kept and used for every translation **until you change it**; changing it
  translates the same text again. **Translate** translates what is selected
  now, **Stop** ends a running translation.
- **Images too:** with a copied image (a screenshot, a photo of a sign)
  and no text, Claude reads the text in the image and translates it, one
  line per line of the image, blocks separated by empty lines. A selected
  part of the image translates only that part. Large images are scaled
  down to at most 2576 pixels per edge first; the translation does not
  scroll with the image.
- **New clipboard text or a new copied image is translated anew** while
  the window monitors the clipboard and the translation is open, but only
  while the window is in the **foreground**, to keep the cost down. What
  is copied while ClipWatch is in the background or in the tray is
  translated once when you bring the window to the front, only the latest.
- The translation **streams in** while Claude writes; the window stays
  usable. The status line names the language Claude found the text to be
  in ("from Ukrainian into Deutsch"). Ctrl+C copies the selected
  translation, or all of it.
- **API key:** needs a key from the
  [Anthropic Console](https://console.anthropic.com/settings/keys), billed
  by use, separately from a claude.ai subscription. **Edit → Claude
  settings** (or the button in the pane) takes it and stores it in the
  **Windows Credential Manager** of your account (*ClipWatch/Anthropic API
  key*), never in the settings file; without a stored key the environment
  variable `ANTHROPIC_API_KEY` is used. The same dialog sets the model
  (default `claude-opus-5-5`, any model id can be typed).
- The text goes to `api.anthropic.com` only when you ask for a
  translation.
- **Help → Claude usage and costs** shows the cost page of the Claude Console
  in a new window's web view, paused so the clipboard does not replace it
  (Monitor clipboard switches back). Sign in once; the web view keeps the
  session. A filter chosen on the page, e.g. the API key of ClipWatch, is
  kept for the next time. Also on the settings page.

### Windows
- **Any number of windows.** Every window can pause monitoring and keep its
  content. Copying a selection switches the source window to paused and shows
  the copy in another window.
- **Edit while paused.** While a window's monitoring is off, its text can be
  edited (undo, cut, paste included). Switching monitoring on again asks
  whether to copy the edited text to the clipboard, drop the edits, or stay
  paused.
- **Light and dark theme:** follows the Windows setting, or can be chosen in
  **View → Theme**.
- **Translate** is also a toolbar button (Ctrl+Shift+T): the selection, or
  the whole text, with Claude.
- **Touch mode** for tablets and a Surface without keyboard (**View → Touch
  mode**: Automatic, On, Off). The menu bar gives way to a **Menu** button
  that opens a panel on the left, as in the Windows calculator: the menus as
  large rows, submenus open in place, **Settings** and **Exit** fixed at
  the bottom. The toolbar
  shows large buttons with their names below, as in Xodo; the fold levels
  are one button with a flyout. The docks (Left, Bottom, Right) are buttons
  of their own while there is room, else one **Panels** button with a
  flyout; what still does not fit goes into **More**. The splitters of the
  docks are wider, with a grip in the middle, and follow the finger. The find and go-to-line bars get larger text, fields and buttons. Context menus open as flyouts with large rows.
  *Automatic* switches with the tablet posture of Windows, e.g. when the
  keyboard of a Surface is detached. Alt and F10 open the panel.
- **Settings page** (**File → Settings**, Ctrl+,): all options in the style
  of the Windows 11 settings, as cards with switches; choices such as the
  theme, the touch mode or the tab size unfold. Works with mouse, keyboard
  and finger; Esc, Backspace or the back button close it. It shows and
  changes the same options as the menus.
- Window geometry and all view options are remembered between sessions.

### Tray, hotkey and single instance
- **Tray icon:** click to hide or show all windows. Hidden windows keep
  following the clipboard.
- **Global hotkey** (default **Win+Shift+V**, configurable): brings ClipWatch to
  the front from any application, and hides it again if it is already in front.
  If another program already uses the combination, the dialog tells you and
  keeps the old one.
- **Tray balloon:** while ClipWatch is in the tray, a notification reports each
  clipboard change (*Text*, *Image*, *1 file*, …) and reminds you of the hotkey.
  Click it to open the window. The notification is silent and never contains
  the clipboard content itself.
- **Options in the File menu:**

  | Option | Effect |
  |---|---|
  | Hide to tray (Ctrl+H) | Hides all windows to the tray. |
  | Allow only one instance | A second start brings the running instance to the front instead. |
  | Start in tray | Starts with only the tray icon visible. |
  | Minimize to tray | A minimized window goes to the tray instead of the taskbar. |
  | Close to tray | Closing the last window (×, Alt+F4, Ctrl+W, …) hides it. Only **Exit** ends ClipWatch. |
  | Tray balloon on clipboard change | Switches the notification on or off. |
  | Global hotkey… | Changes or disables the hotkey. |

### Updates
ClipWatch notices a newer release or build and offers to switch to it.

- **Where it looks** is set per machine in **Help → Check for updates…** (also
  **Updates…** in **Help → About**, which shows when the running build was linked).
  Empty (or `github`) means the **latest release on GitHub**
  ([kokolorix/ClipWatch](https://github.com/kokolorix/ClipWatch/releases)).
  Instead, the source can be a folder (e.g. the deploy folder on pCloud Drive,
  `P:\Sachen\SW\Tools\ClipWatch` or its `x64` subfolder; enter the folder
  ClipWatch runs from to update from there), a **pCloud share link** of that
  folder or the URL of a `ClipWatch.version.json`. The source is kept in the
  Windows Credential Manager (`ClipWatch/Update source`, per machine), not in
  `window.json`.
- **GitHub releases:** a release is newer when the version in its tag
  (`Version1.0.0.240`) is larger than the running one. **Update and restart**
  downloads the ZIP for the running platform (x64 or ARM64), checks it against
  the SHA-256 GitHub publishes and against the marker in it (size, SHA-256,
  link time, processor), replaces `ClipWatch.exe`, `ClipWatch.pdb` and
  `ClipWatch.version.json` (each via `.new`/`.old`) and restarts. **Release
  page** opens the release in the browser, for the notes or a download by
  hand, e.g. when ClipWatch runs from a folder it may not write to.
- **What it compares (folder, link):** the Release build writes `ClipWatch.version.json` next
  to the executable (version, branch, commit, link time, SHA-256). A build with
  a later link time is newer, even with the same version number. Without the
  marker, a local folder still works: the version is then read from the
  `ClipWatch.exe` there.
- **When:** 20 s after the start, then every six hours for GitHub, every
  10 minutes for a folder and every hour for a link. A newer build is reported
  once in a tray balloon (click it to open the dialog), and the Help and tray
  menus show *Update to …*. The periodic checks can be turned off in the
  update dialog, under **Help → Check for updates automatically** or on the
  settings page (`checkForUpdates` in `window.json`).
- **Update and restart from a folder or a link:** if the source is the folder ClipWatch runs from, it
  only restarts. Otherwise it copies or downloads the new `ClipWatch.exe`,
  checks size, SHA-256 and link time, swaps it in (the old one is renamed to
  `ClipWatch.exe.old` and removed after the restart) and restarts. The new
  instance waits until the old one has saved its settings.
- **Source = own folder on pCloud Drive:** pCloud replaces the executable only
  once no process has it loaded or open. A copy in `%TEMP%` (with `%TEMP%` as
  its current folder) therefore waits for the old process to end and watches
  the file only through the directory listing (size, write time), without
  opening it; only after a change that has held for two seconds does it read
  the link time once. If that takes more than a few seconds, a dialog shows the
  wait, with **Start the current file now** and **Cancel**. There is no time
  limit. The new instance waits for the copy to end and deletes it.

## Keyboard shortcuts

| Keys | Command |
|---|---|
| Win+Shift+V *(configurable)* | Show / hide ClipWatch from anywhere |
| Ctrl+M | Monitor clipboard on/off (this window) |
| Alt+Left / Alt+Right, mouse and keyboard Back / Forward | Clipboard history (Win+V): back to the older / forward to the newer entry; in the web page view they navigate the page |
| Ctrl+, | Settings page |
| Ctrl+N / Ctrl+W | New window / close window |
| Ctrl+Q | Exit ClipWatch (all windows) |
| Ctrl+H | Hide to tray |
| Ctrl+C, Ctrl+Ins | Copy selection |
| Ctrl+A | Select all |
| Ctrl+S / Ctrl+E | Save clipboard to file / open folder of clipboard files |
| Ctrl+Shift+F | Format JSON, XML, CSV; Base64 and rich text as pages or image; Markdown and HTML as a web page |
| Ctrl+Shift+W | Show web addresses as the page (on/off) |
| Alt+Left / Alt+Right / F5 | Back, forward, reload in the web page view, while the page has the focus |
| Ctrl+Shift+A / Ctrl+Shift+C | Select / copy string or XML element content |
| Ctrl+Shift+B | Copy as Base64 |
| Ctrl+G | Copy new GUID |
| Ctrl+Shift+Q | XPath filter: open, focus, close (in it: Ctrl+Space suggests, Enter keeps the expression, Escape back to the text) |
| Ctrl+Shift+X | XPath of the XML element or JSON value at the caret into the filter |
| Ctrl+Shift+T | Translate the selection, or the whole text, with Claude |
| Ctrl+Shift+E | Explorer: open, focus, close (in it: Ctrl+C copies the selection as files, Ctrl+F in its fields goes to the search, in the tree it finds in the shown file, F5 reads the tree again) |
| Ctrl+B / Ctrl+J / Ctrl+Alt+B | Left / bottom / right dock edge on or off |
| Alt+Z | Word wrap |
| Ctrl+F, F3, Shift+F3 | Find, next, previous |
| Alt+L (in the search bar) | Show only the lines with matches |
| Alt+G | Go to line |
| Alt+0 / Alt+Shift+0 | Fold all / unfold all |
| Alt+1 … Alt+5 | Fold level 1 … 5 |
| Ctrl++ / Ctrl+- / Ctrl+0, Ctrl+Wheel | Zoom in / out / reset |
| Ctrl+R / Ctrl+Shift+R | Rotate image right / left |

**Help → About** lists all shortcuts. The list is built from the accelerator
table, so it is always complete.

## Requirements

- Windows 10 (1607) or later, x64, ARM64 or x86.
- To build: Visual Studio 2026 (toolset v145) with the *Desktop development
  with C++* workload.
- For the XPath filter (optional, x64 only): the
  [SaxonC-HE 13.1.1 SDK](https://www.saxonica.com/download/c.xml) and, at run
  time, the Visual C++ 2015–2022 Redistributable (x64).

## Building

```text
git clone https://github.com/kokolorix/ClipWatch.git
```

1. Open `ClipWatch.slnx` in Visual Studio.
2. Choose the configuration (Debug/Release) and the platform (x64, ARM64 or
   Win32).
3. Build. Scintilla, Lexilla and lunasvg are built first as static libraries,
   from the sources in `ThirdParty/`, and linked into `ClipWatch.exe`. The
   WebView2 SDK comes from NuGet (`packages.config`, restored by Visual Studio
   into `packages/`); its loader is linked statically.

The output is a single, self-contained `ClipWatch.exe`.

A Release build also writes `ClipWatch.version.json` next to it
(`Tools/WriteBuildInfo.ps1`). If `P:\Sachen\SW\Tools\ClipWatch\<platform>`
exists, `Tools/Deploy.ps1` deploys there. It first ends a ClipWatch that runs
from that folder (it asks it to close, and after 5 s kills it). Then it copies
the exe, its `ClipWatch.pdb` and the log scripts, retrying while the file is
still locked, and the marker last. The PDB lets a debugger or a crash dump
analysis resolve the symbols of exactly this build; if it is missing, the
build warns (`DEPLOY002`) and removes a stale PDB from the deploy folder. A file that cannot be written fails the build. The update check
reads the marker, see [Updates](#updates).

### GitHub release
The helper project **Release** (`release/Release.vcxproj`, in the solution's
*Tools* folder) is built on request only: right click → Build. It builds
`ClipWatch.vcxproj` in Release for x64 and ARM64, whatever configuration is
selected, then `Tools/PublishRelease.ps1` packs each platform into
`ClipWatch.Version.<version>.<platform>.zip` (folder `<platform>/` with
`ClipWatch.exe`, `ClipWatch.pdb` and `ClipWatch.version.json`, the layout the
update expects), creates the tag `Version<version>` on the built commit and the
release *Version &lt;version&gt;* with `release/ReleaseNotes.md` as its text
(`{version}` is replaced) and the ZIPs as its assets. The ZIPs stay in
`ClipWatch\release\`.

1. Write `release/ReleaseNotes.md`, commit and push.
2. Build the project **Release**.

A dirty tree, a commit that is not on GitHub yet or an existing tag stops it.
It needs the [GitHub CLI](https://cli.github.com), signed in with
`gh auth login`. `msbuild release\Release.vcxproj -p:ReleaseDraft=true`
creates a draft, which the update check does not see until it is published.
`saxonc-core-he.dll` is not packed; an update leaves a copy next to
`ClipWatch.exe` alone.

### XPath filter (optional)
SaxonC is about 100 MB and not in the repository. Unpack the SDK to
`ThirdParty/saxonc/` as described in `ThirdParty/README.md` and build for
x64: the build output says *XPath filter: with SaxonC-HE*, SaxonC's C++ API
is compiled in from the SDK's sources, and `saxonc-core-he.dll` is copied next
to `ClipWatch.exe`. Deploy the two together. Such a `ClipWatch.exe` contains
SaxonC's C++ API unchanged (MPL 2.0); its source is part of the SDK from
saxonica.com. Without the SDK,
and for ARM64 and Win32, ClipWatch is built without the XPath engine.

### Documentation (optional)
A custom build step generates the developer documentation with
[Doxygen](https://www.doxygen.nl) from `ClipWatch.dox`, with `mainpage.md`
(German) as the main page. The diagrams are PlantUML blocks in Markdown. They
need Java, and `PLANTUML_JAR_PATH` must point to
`Tools/plantuml-java8-SNAPSHOT.jar`.

## Settings and logs

| What | Where |
|---|---|
| Settings (window geometry, view options, tray options, hotkey, XPath history, the explorer's roots, the translation's language and model, and where the tools are docked) | `%LOCALAPPDATA%\ClipWatch\window.json` |
| Logs (tab-separated, the last ten runs) | `%LOCALAPPDATA%\ClipWatch\Logs\` |
| Update source of this machine | Windows Credential Manager, generic credential `ClipWatch/Update source` |

Every option is saved as soon as you change it. `window.json` is plain JSON and
can be edited by hand. For example, the hotkey is stored as readable text:

```json
"view": {
  "theme": "system",
  "singleInstance": true,
  "startInTray": false,
  "minimizeToTray": false,
  "closeToTray": false,
  "trayNotifications": true,
  "hotkey": "Win+Shift+V",
  "hotkeyEnabled": true
}
```

**Help → Open log** opens the current log.

## Project layout

| Path | Contents |
|---|---|
| `ClipWatch.cpp` | Entry point, message loop, About dialog |
| `MainWindow.*` | Top-level window: toolbar, menus, clipboard monitoring, copy workflow |
| `ContentWindow.*`, `ContentView.*` | Own view for text, tables, properties and images, with selection |
| `CodeWindow.*`, `CodeTouch.cpp`, `CodeStyles.*`, `DfmLexer.*` | Scintilla code view, its touch handling, styles, DFM lexer |
| `FilterWindow.*`, `XPathEngine.*` | XPath filter; XPath 3.1 with SaxonC-HE on a worker thread |
| `DockPane.*`, `DockManager.*` | Pane that docks to an edge of the main window or floats, with splitter, header buttons and tabs at the bottom; the manager decides which pane a tool goes to and switches edges on and off |
| `ExplorerWindow.*`, `ExplorerScan.*`, `ZipArchive.*` | Explorer: tree of folders and archives, file name filter and text search with regular expressions on a worker thread, ZIP reader with its own inflate |
| `TranslationWindow.*`, `ClaudeApi.*` | Translation pane with synchronized scrolling; the API key in the Credential Manager and the streamed Messages API request over WinHTTP on a worker thread |
| `XPathCompletion.*` | Suggestions for the XPath filter (Ctrl+Space): names of the text, axes, functions, operators |
| `SyntaxHighlighter.*`, `Formatter.*` | Language detection, tokenizers, JSON/XML/CSV formatting |
| `Clipboard.*`, `ClipboardImage.*`, `FileInspector.*`, `PdfPreview.*`, `RtfPreview.*`, `SvgPreview.*`, `Markdown.*`, `WebPreview.*`, `Base64.*`, `MediaType.*` | Reading and writing the clipboard, images, file inspection, PDF and RTF pages, SVG, Markdown to HTML, the web page view (WebView2), Base64 |
| `TouchMenu.*`, `SettingsPage.*`, `TouchUi.*` | Touch mode: menu panel and flyouts, the settings page, their shared drawing and scrolling |
| `TrayIcon.*`, `GlobalHotkey.*`, `SingleInstance.*` | Tray icon and balloons, global hotkey and its dialog, single instance |
| `Updater.*`, `GitHubRelease.*`, `Credentials.*`, `Tools/WriteBuildInfo.ps1`, `Tools/Deploy.ps1`, `Tools/PublishRelease.ps1`, `release/` | Update check (GitHub release, folder, pCloud link), update dialog and restart; values in the Credential Manager; the version marker and the deploy of the post-build step; publishing a GitHub release |
| `WindowState.*`, `Json.*`, `Theme.*`, `Log.*` | Settings, JSON parser, light/dark theme, logging |
| `ThirdParty/` | Scintilla 5.5.2, Lexilla 5.5.4 and lunasvg 3.5.0 (sources, licenses, projects) |

## Third-party software

| Library | Version | License |
|---|---|---|
| [Scintilla](https://www.scintilla.org) | 5.5.2 | HPND, see `ThirdParty/scintilla/License.txt` |
| [Lexilla](https://github.com/ScintillaOrg/lexilla) | 5.5.4 | HPND, see `ThirdParty/lexilla/License.txt` |
| [lunasvg](https://github.com/sammycage/lunasvg) with [plutovg](https://github.com/sammycage/plutovg) | 3.5.0 / 1.3.1 | MIT, see `ThirdParty/lunasvg/License.txt` and `ThirdParty/lunasvg/plutovg/License.txt` |
| [SaxonC-HE](https://www.saxonica.com/saxon-c/index.xml) (optional, not in the repository) | 13.1.1 | MPL 2.0, see `ThirdParty/saxonc/notices/LICENSE.txt` |

All are included unchanged. Only the lexers ClipWatch uses are compiled. See
`ThirdParty/README.md` for how to update them or add a lexer.

## License

ClipWatch is released under the [MIT License](LICENSE). Scintilla, Lexilla, lunasvg and SaxonC keep their own licenses (see above).
