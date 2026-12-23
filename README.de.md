<p align="center">
  <img src="ClipWatch.png" alt="ClipWatch" width="96">
</p>

<h1 align="center">ClipWatch</h1>

<p align="center">
  Ein kleiner, schneller Zwischenablage-Viewer für Windows: Text, Code, Bilder und kopierte Dateien auf einen Blick.
</p>

<p align="center">
  <a href="README.md">English</a> · <b>Deutsch</b>
</p>

---

ClipWatch überwacht die Windows-Zwischenablage und zeigt an, was gerade
darin liegt. Text erscheint als Text, Quellcode mit Syntax-Highlighting und
Falten, Bilder in Originalauflösung. Bei kopierten Dateien zeigen Text- und
Bilddateien ihren Inhalt, alle anderen ihr Format und ihre Eigenschaften.
ClipWatch ist eine native Win32-Anwendung in C++20, ohne
Laufzeitabhängigkeiten und ohne Installer: eine einzige EXE.

## Funktionen

### Inhalt der Zwischenablage
- **Text und Code:** (bei pausierter Überwachung editierbare)
  [Scintilla](https://www.scintilla.org)-Ansicht mit Zeilennummern, Falten,
  Minimap (Breite am Rand ziehbar, die Schrift wächst mit; scrollt wie in VS Code), Klammer-Markierung, Hervorhebung des markierten Worts, Zoom,
  Statuszeile (Cursorposition bzw. Anfang und Ende der Markierung mit Anzahl
  Zeichen und Zeilen, Tabulatorbreite, Sprache, Zoom wie „Zoom 120%“; ein Klick
  auf die Sprache wählt eine andere, einer auf den Zoom bietet Vergrößern,
  Verkleinern und 50/75/100/150/200 %, ein Doppelklick setzt ihn auf 100 %
  zurück; ein-/ausblendbar über
  **View → Status bar**) und
  Suchleiste, auch mit regulären Ausdrücken; ihr Zeilenfilter (Alt+L) zeigt
  mit denselben Optionen nur noch die Zeilen mit Treffern. Die Tabulatorbreite (1–8,
  Standard 3) lässt sich über **View → Tab size** oder per Klick in der
  Statuszeile einstellen. **View → Show symbol** macht wie in Notepad++
  Unsichtbares sichtbar: Leerzeichen und Tabs, Zeilenenden (CR, LF, CRLF),
  nicht druckbare Unicode-Zeichen (NBSP, Zero Width Space, LRM/RLM, BOM … als
  kleine Kürzel), Steuerzeichen und Unicode-Zeilenenden (ausgeschaltet
  verborgen), alles auf einmal, Einrückungslinien und das Umbruchsymbol. Die
  Wahl wird gespeichert.
- **Syntax-Highlighting mit automatischer Spracherkennung:** JSON/JSONC, XML,
  HTML, C/C++, C#, JavaScript/TypeScript, SQL (T-SQL und ANSI), PowerShell,
  Python, INI, CSV/TSV, Batch, Markdown, YAML, Pascal/Delphi, CSS und
  Delphi-Formulare (DFM/LFM/FMX, mit eigenem Lexer). Über das Menü
  **Language** lässt sich eine Sprache erzwingen.
- **Touch wie im Browser:** Ein Finger scrollt den Text (mit Nachlauf), Tippen
  setzt den Cursor, Doppeltippen markiert das Wort. Bleibt der Finger liegen,
  wird das Wort darunter markiert (in den Zeilennummern die Zeile); weiter
  ziehen erweitert die Markierung wortweise. Zwei große Greifer unter den
  Enden der Markierung passen sie an, am oberen oder unteren Rand scrollt der
  Text mit. Eine Leiste über der Markierung bietet **Copy** (bei editierbarem
  Text auch **Cut** und **Paste**), **Select all**, **Line**, **Sentence**,
  **Paragraph**, den umgebenden **String** bzw. das **Element** und **…** für
  das ganze Kontextmenü. Tippen auf die Markierung blendet die Leiste ein und
  aus; Tasten, die Maus oder Tippen daneben beenden sie. Zwei Finger zoomen
  die Schrift (Pinch), wie Ctrl+Mausrad; die Zeile zwischen den Fingern
  bleibt unter ihnen. Maus und Stift
  verhalten sich wie bisher. Zeile, Satz und Absatz markieren gibt es auch im
  Kontextmenü.
- **Format:** JSON und XML werden eingerückt, CSV/TSV erscheint als Tabelle.
  Eine einzelne Zeile Plain text mit durch `;`, `|` oder `,` getrennten
  Einträgen, etwa eine `PATH`-Variable, erscheint mit einem Eintrag pro Zeile.
  Kommentare, Reihenfolge der Keys und Zahlenschreibweise bleiben erhalten.
  Nicht wohlgeformter Text wird unverändert gezeigt.
- **Ebenen falten:** Die Toolbar-Knöpfe 1–5 (Alt+1 … Alt+5) klappen alle
  Blöcke einer Verschachtelungstiefe zu. Die Auswahl bleibt gespeichert.
- **Base64-codierte PDFs und Bilder:** Text, der ein PDF, RTF, PNG, JPEG, GIF, BMP,
  WebP, TIFF, Icon, HEIF, AVIF oder SVG in Base64 ist (aus JSON, XML, einer Data-URI
  oder einem Log, auch mit Zeilenumbrüchen, Anführungszeichen oder
  ausgeschriebenen `\r\n`- und `\/`-Escapes), erscheint als Seitenvorschau
  oder als Bild. **Ctrl+Shift+F** schaltet wie bei der CSV-Tabelle zwischen
  Vorschau und Text um. **Zwischenablage in Datei speichern** bietet die
  dekodierte Datei an.
- **Rich Text:** Was Word, WordPad oder Outlook kopieren („Rich Text Format“),
  erscheint als Seiten, umbrochen auf das Papierformat des Dokuments wie in
  einer Druckvorschau, mit Seitenzahl und Seitenformat. Text, der Code, CSV
  oder Markdown ist, bleibt in der Code-Ansicht, der Tabelle bzw. der
  Markdown-Vorschau, weil auch Visual Studio und Excel RTF dort ablegen. **Ctrl+Shift+F** zeigt den reinen Text;
  **Zwischenablage in Datei speichern** bietet eine `.rtf`-Datei an.
- **SVG:** Text in der Zwischenablage, der ein SVG-Dokument ist (aus einem
  Editor oder der Quelltextansicht eines Browsers kopiert), erscheint als Bild
  über seinem Quelltext. **Ctrl+Shift+F** zeigt nur den Text;
  **Zwischenablage in Datei speichern** bietet eine `.svg`-Datei an.
- **Markdown und HTML:** Text in der Zwischenablage, der als Markdown oder
  HTML erkannt wird (oder im Menü **Language** darauf gestellt ist), erscheint
  als Webseite im ganzen Fenster, mit WebView2, der in Windows eingebauten
  Edge-Engine. Markdown (CommonMark mit GitHubs Tabellen, Aufgabenlisten,
  Durchstreichen und Autolinks) sieht aus wie auf GitHub, in den Farben des
  Themes: Bilder, HTML-Blöcke wie ein zentriertes Logo, Badges und
  Code-Blöcke, hervorgehoben wie in der Code-Ansicht. HTML erscheint, wie es
  ist, auf Weiß wie im Browser. Skripte laufen nicht, Frames und Formulare
  werden nicht geladen. Der Text lässt sich markieren und kopieren; **Copy**
  legt ihn als reinen Text und als HTML ab, sodass Word oder Outlook die
  Formatierung behalten. Links öffnen sich im Browser, **Ctrl+Mausrad** und
  **Ctrl++ / Ctrl+-** zoomen. **Ctrl+Shift+F** zeigt den Quelltext in der
  Code-Ansicht, ebenso, wenn die WebView2-Runtime fehlt; **Zwischenablage in
  Datei speichern** bietet eine `.md`- bzw. `.html`-Datei an.
- **Webseiten:** Ist **View > Preview web pages (URLs)** (**Ctrl+Shift+W**)
  eingeschaltet, zeigt Text in der Zwischenablage, der aus einer einzigen
  http- oder https-Adresse besteht, diese Seite, geladen wie im Browser, mit
  Skripten. Sie bleibt stumm, bekommt keine Downloads und keine
  Berechtigungen wie Kamera oder Standort, und Links, die ein neues Fenster
  öffnen, gehen an den Standardbrowser. Die Option ist anfangs aus, weil das
  Laden die Seite kontaktiert; sie wird gespeichert.
- **In Webseiten navigieren:** Solange eine Seite angezeigt wird (Markdown,
  HTML oder eine Webadresse), zeigt die Toolbar **Back**, **Forward** und
  **Reload**, ebenso **View > Navigate web page** und in der Seite **Alt+Links**,
  **Alt+Rechts** und **F5**. Der Verlauf beginnt mit jedem neuen Inhalt der
  Zwischenablage neu; Back führt also nie zu einem früheren.
- **String-Literale und XML-Elemente:** **Select string/element content**
  (Ctrl+Shift+A, nochmals für die Anführungszeichen dazu) und **Copy
  string/element content** (Ctrl+Shift+C), auch im Kontextmenü der
  Textansicht, nehmen den String, in dem der Cursor steht, etwa einen langen
  Base64-Wert in JSON. Die Kopie erscheint dekodiert in einem anderen Fenster.
  In XML und HTML nehmen sie den Inhalt des Elements, in dem der Cursor steht
  (zwischen seinen Tags; ein Cursor in einem Tag nimmt dessen Element),
  Anführungszeichen nur in Attributwerten. Nochmals Ctrl+Shift+A wählt das
  Element mit seinen Tags, dann den Inhalt des Elternelements und so weiter
  bis zur Wurzel.
- **Copy as Base64** (Ctrl+Shift+B) und **Copy as data URI**: eine kopierte
  Datei, das Bild der Zwischenablage (als PNG) oder dekodierte Base64-Daten als
  eine Zeile Base64.
- **Copy encoded / Copy decoded** (Menü Edit und Kontextmenüs) wandeln die
  Auswahl um, sonst den String oder das XML-Element, in dem der Cursor steht, und kopieren das
  Ergebnis:
  - **Base64:** der Text als UTF-8; dekodiert zurück in Text (UTF-8, UTF-16
    mit Byte Order Mark oder Windows-1252). Dekodierte Binärdaten werden nicht
    kopiert; eine Meldung nennt, was es ist.
  - **JSON string:** maskiert `"`, `\` und Steuerzeichen (`\n`, `\u0001`, …),
    ohne Anführungszeichen hinzuzufügen; beim Dekodieren darf das Literal
    samt Anführungszeichen ausgewählt sein.
  - **URL:** Prozent-Kodierung von UTF-8, nur `A-Z a-z 0-9 - . _ ~` bleiben;
    beim Dekodieren wird `+` zum Leerzeichen.
  - **XML:** `& < > " '` als `&amp; &lt; &gt; &quot; &apos;`; beim Dekodieren
    auch `&#65;`, `&#x41;` und `&nbsp;`, andere Entities bleiben stehen.
- **New GUID** (Ctrl+G, Menü Edit und Tray-Menü): kopiert eine neue GUID.
  Unter Edit > New GUID lässt sich einstellen, ob sie mit geschweiften
  Klammern `{...}` und in Groß- oder Kleinbuchstaben geschrieben wird; der
  Menüeintrag zeigt das Format.
- **Bilder:** PNG mit echter Transparenz (per WIC), DIB/DIBV5 und Bitmap.
  Wer ein Rechteck aufzieht, kopiert diesen Ausschnitt in voller Auflösung.
  **Ctrl+Mausrad** zoomt um den Mauszeiger (5 % bis 3200 %, vergrößerte
  Pixel bleiben scharfe Quadrate), **Ctrl++ / Ctrl+-** zoomen ebenso, wenn
  der Bildbereich den Fokus hat, **Ctrl+0** passt die Bilder wieder an die
  Breite an; mit gedrückter mittlerer Maustaste verschiebt man ein
  gezoomtes Bild. Auf dem Touchscreen zoomen zwei Finger (Pinch) stufenlos
  um die Stelle zwischen ihnen. SVG wird bei jedem Zoom neu gerendert und
  bleibt scharf.
  **Ctrl+R / Ctrl+Shift+R** (Menü View, Toolbar-Knopf *Rotate* oder
  Kontextmenü) drehen das Bild um 90° im / gegen den Uhrzeigersinn, etwa ein
  quer aufgenommenes Foto; Kopieren, Als Base64 kopieren und ein gewählter
  Ausschnitt verwenden danach das gedrehte Bild.
- **Kopierte Dateien**, aus dem Explorer, aus dem Projektmappen-Explorer von
  Visual Studio oder aus VS Code:
  - Bilddateien werden angezeigt, mit Abmessungen, Pixelformat, Codec und
    EXIF-Orientierung.
  - PDF-Dateien zeigen ihre ersten Seiten (standardmäßig 5, einstellbar unter
    **View → Page preview**, bis 20 oder aus), dazu Seitenzahl und Seitenformat.
    Gerendert wird mit dem in Windows eingebauten PDF-Renderer.
  - RTF-Dateien zeigen ihre ersten Seiten ebenso, gerendert mit dem in Windows
    eingebauten RichEdit-Control; mit ausgeschalteter Seitenvorschau ihren
    Quelltext.
  - SVG-Dateien zeigen das gerenderte Bild (mit [lunasvg](https://github.com/sammycage/lunasvg),
    auf Weiß, in der Größe des Dokuments), Größe und viewBox und darunter den
    Quelltext.
  - Eine einzelne Markdown- oder HTML-Datei (`.md`, `.markdown`, `.html`,
    `.htm` ... oder als solche erkannter Text) erscheint als Webseite wie in
    der Zwischenablage; Bilder mit relativen Pfaden kommen aus dem Ordner der
    Datei. Links auf andere Dateien öffnen diese in ihrem Programm.
  - Textdateien werden am Inhalt erkannt (BOM, UTF-16- und UTF-8-Heuristik)
    und mit Encoding und Zeilenenden angezeigt.
  - Andere Dateien zeigen Typ, zugeordnetes Programm, MIME-Typ,
    Versionsressource und Shell-Eigenschaften. Das Format wird an der Signatur
    erkannt (PE, ELF, ZIP-basierte Formate, WAV, MP4/HEIF …), dazu kommt ein
    Hexdump der ersten Bytes. Verknüpfungen (`.lnk`) zeigen zusätzlich Ziel,
    Argumente, Arbeitsverzeichnis, Kommentar, Tastenkombination, Fenstermodus
    und Symbol.
  - Ordner zeigen, wie viele Dateien und Unterordner sie enthalten und wie
    groß diese zusammen sind.
  - Junctions, symbolische Links (auf Dateien und Ordner), Volume-Mountpoints
    und App-Ausführungsaliase zeigen Link-Typ und Ziel, direkt aus dem Link
    gelesen, ohne ihm zu folgen.
  - Die Shell-Eigenschaften stehen direkt unter der Haupttabelle; der Inhalt
    (Ordnerbaum, Archivbaum, PDF-Seiten, Hexdump) folgt darunter.
- **Zwischenablage in Datei speichern** (Ctrl+S) und **Ordner der kopierten
  Dateien öffnen** (Ctrl+E).

### Explorer
- **View → Explorer** (Ctrl+Shift+E oder der Knopf **Explorer** in der
  Toolbar) öffnet einen Baum aus Ordnern und ZIP-Archiven, wie der Explorer
  von Visual Studio Code. Seine Wurzeln sind die zuletzt kopierten Ordner
  und Archive (eine Änderung der Zwischenablage mit mindestens einem Ordner
  oder Archiv ersetzt sie), darauf gezogene Ordner oder solche, die mit
  **Open folder…** im Kontextmenü gewählt wurden; sie bleiben für den
  nächsten Start. Liegt beim Öffnen des Explorers eine Datei in der
  Zwischenablage, wird sie im Baum markiert, und ihr Ordner wird zur Wurzel,
  wenn sie unter keiner liegt, außer die Wurzeln wurden seit dem Start von
  ClipWatch von Hand gewählt (Open folder, hineingezogen).
- Ordner und Archive öffnen sich bei Bedarf. **ZIP-Archive** (auch docx,
  xlsx, jar, nupkg, …) öffnen sich wie Ordner; ihre Einträge werden gelesen,
  ohne das Archiv zu entpacken.
- **Filter** für Dateinamen und **Suche** im Text der Dateien, jeweils mit
  den Schaltern der Suchleiste: **Aa** Groß-/Kleinschreibung, **W** ganzes
  Wort (Suche), **.\*** regulärer Ausdruck (ECMAScript). Der Filter nimmt
  **Jokerzeichen** wie im Explorer (`*.cpp; *.h`; ohne Jokerzeichen passt
  jeder Name, der den Text enthält), die Suche einfachen Text, außer **.\***
  ist an. Alt+C, Alt+W, Alt+R im Feld schalten sie um. Der Baum zeigt dann
  nur, was passt, bis dorthin aufgeklappt; die Suche listet unter jeder
  Datei die gefundenen Zeilen mit hervorgehobenem Treffer. **☰** in der
  Zeile des Filters (Alt+L) listet die gefundenen Dateien flach, ohne
  Ordnerstruktur, jede mit ihrem Ordner in Grau. Beides läuft im Hintergrund und schaut auch in
  Archive. Die Statuszeile zählt Dateien und Zeilen oder zeigt den Fehler
  eines Ausdrucks.
- Was ausgewählt ist, zeigt das Hauptfenster **so, als wäre es im Explorer
  kopiert worden**: eine Datei mit Text, Bild oder Eigenschaften, ein Ordner
  mit seinem Baum, mehrere mit Ctrl oder Shift. Einträge von Archiven werden
  dafür in einen temporären Ordner entpackt. Eine Zeile der Suche zeigt ihre
  Datei mit markiertem Treffer. Das Fenster pausiert, wie bei Copy. **Ctrl+F**
  im Baum öffnet die Suchleiste der gezeigten Datei; ist kein Text zu sehen,
  springt es ins Suchfeld des Explorers.
- **Ctrl+C** legt die Auswahl als Dateien in die Zwischenablage, bereit zum
  Einfügen im Explorer. Das Kontextmenü kopiert auch den Pfad, zeigt das
  Element im Datei-Explorer, entfernt eine Wurzel und liest den Baum neu
  (F5).

### Docks
- Der Explorer, der XPath-Filter und die Übersetzung sind **Werkzeugfenster**, die an einen
  Rand des Hauptfensters andocken (links, oben, rechts, unten) oder in einem
  eigenen Fenster schweben. Werkzeuge am selben Rand teilen ihn sich mit
  **Reitern unten**, wie in Visual Studio; wer einen Reiter aus der Leiste
  zieht, lässt ihn schweben, ein Mittelklick schließt ihn.
- **View → Docks** schaltet die Ränder aus und wieder ein, wie die
  Umschalter für Seitenleiste und Panel in Visual Studio Code: **Left**
  (Ctrl+B), **Top**, **Right** (Ctrl+Alt+B) und **Bottom** (Ctrl+J), auch
  mit den drei Knöpfen am Ende der Toolbar. Ein ausgeschalteter Rand behält
  seine Werkzeuge offen; ein leerer Rand öffnet das Werkzeug, das zuletzt
  dort war.

### XPath-Filter
- **Edit → XPath filter** (Ctrl+Shift+Q oder der Knopf **XPath** in der
  Toolbar) öffnet einen Bereich, der den Text des Fensters mit **XPath 3.1**
  filtert. Das Ergebnis steht in einer eigenen Code-Ansicht (Highlighting,
  Falten, Suche) und folgt der Eingabe. Der Filter folgt seinem Fenster:
  neuer Text in der Zwischenablage wird gleich gefiltert.
- **Andocken** wie die Panels von Visual Studio Code: der Bereich sitzt
  zuerst rechts neben dem Text, unter der Toolbar, mit einem Splitter für
  die Größe. Die Knöpfe in seiner Kopfzeile docken ihn **links**, **unten**
  oder **rechts** an, lassen ihn in einem eigenen Fenster **schweben** oder
  schließen ihn; ein Rechtsklick auf die Kopfzeile bietet auch **oben**, ein
  Doppelklick wechselt zwischen angedockt und schwebend. Wer die Kopfzeile
  zieht, holt den Bereich in ein schwebendes Fenster heraus; wird ein
  schwebendes Fenster nahe an einen Rand des Hauptfensters geschoben, zeigt
  eine Markierung, wo es beim Loslassen andockt (mit Ctrl bleibt es
  schwebend). Auch unter **Edit → XPath filter position**. Rand, Größe und
  Platz des schwebenden Fensters bleiben fürs nächste Mal. An einem Rand,
  an dem schon der Explorer sitzt, teilen sich beide den Rand mit Reitern
  (siehe Docks).
- Ctrl+Shift+Q öffnet den Filter, setzt den Fokus hinein und schließt ihn,
  wenn er den Fokus schon hat. Solange der Fokus im Filter ist, wirken die
  Tastenkürzel auf sein Ergebnis (Ctrl+C, Ctrl+F, Alt+1..9, Ctrl+W schließt
  den Filter). Escape im Ausdruck gibt den Fokus an den Text zurück; ein
  schwebender Filter schließt sich.
- **Eingabe:** *Auto* nimmt XML oder JSON nach dem Inhalt; *XML*, *JSON* und
  *Text* erzwingen es.

  | Eingabe | Kontext-Item | Beispiel |
  |---|---|---|
  | XML | der Dokumentknoten | `//book[price > 10]/title` |
  | JSON | der geparste Wert (Map, Array), wie ihn `parse-json` liefert | `?store?book?*[?price > 10]?title` |
  | Text | der Text als ein String | `tokenize(., '\r?\n')[contains(., 'ERROR')]` |

- Präfixe, die am Wurzelelement deklariert sind, gehen direkt. Mit
  **Any ns** trifft ein Name ohne Präfix wie `book` auch Elemente in einem
  Namespace; ein Default-Namespace braucht so kein Präfix.
- Knoten erscheinen als eingerücktes XML, Maps und Arrays als eingerücktes
  JSON, Attribute als `name="value"`, andere Werte als ihr String. Die
  Statuszeile nennt Anzahl und Zeit oder den Fehler im Ausdruck; bei einem
  Fehler bleibt das letzte Ergebnis stehen.
- **Ctrl+Space** zeigt, was an der Schreibmarke folgen kann: die Namen von
  Elementen, Attributen oder JSON-Schlüsseln des Textes, die dort passen
  (nach `//book/` die Kinder und Attribute von `book` sowie Funktionen wie `name()`, nach `?store?` die
  Schlüssel von `store`), Achsen, Funktionen, nach einem vollständigen
  Operanden die Operatoren, nach `cast as` die Typen. Weitertippen grenzt
  die Liste ein, Enter oder Tab fügt ein, Escape schließt; ein einziger
  Treffer wird gleich eingefügt.
- **Edit → XPath of element to filter** (Ctrl+Shift+X, auch im
  Kontextmenü des Texts) setzt den Pfad zum XML-Element oder JSON-Wert am
  Cursor in den Filter, der sich nötigenfalls öffnet: `/catalog/book[2]/title`,
  auf einem Attribut mit `/@id`; bei JSON `?store?book?2?title` (Arrays
  zählen ab 1, andere Schlüssel als `?("first name")`). Eine Position nur,
  wo Geschwister gleich heißen.
- **Enter** merkt sich den Ausdruck in der Liste (Alt+Unten, die letzten 25).
  **Ctrl+C** kopiert die Auswahl, ohne Auswahl das ganze Ergebnis; wie bei
  jedem Kopieren in ClipWatch pausiert das Quellfenster, und ein anderes
  zeigt die Kopie.
- Nutzt [SaxonC-HE](https://www.saxonica.com/saxon-c/index.xml) 13 (nur
  x64). Sein Kern, `saxonc-core-he.dll` (etwa 100 MB), wird bei der ersten
  Abfrage geladen; ohne ihn läuft ClipWatch wie bisher, und das
  Filterfenster sagt, was fehlt.

### Übersetzung mit Claude
- **Edit → Translate with Claude** (Ctrl+Shift+T, auch im Kontextmenü des
  Textes) schickt die **Auswahl**, ohne Auswahl den **ganzen Text**, an
  Claude (Messages API von Anthropic) und zeigt die Übersetzung in einem
  Bereich **neben dem Text**, zuerst rechts angedockt; wie die anderen
  Werkzeuge dockt er an jeden Rand an oder schwebt.
- **Scrollt mit dem Original**: Claude soll die Zeilen beibehalten, Zeile
  *n* der Übersetzung ist also Zeile *n* des Textes. Wer eine Seite scrollt,
  scrollt die andere an dieselbe Zeile, auch innerhalb umbrochener Zeilen.
  Stimmen die Zeilenzahlen doch nicht überein, werden die Zeilen anteilig
  zugeordnet. Die Übersetzung bricht lange Zeilen um wie der Text (View →
  Word wrap).
- **Markiert mit dem Original**: Wer auf einer Seite Zeilen (einen Absatz)
  markiert, markiert auf der anderen die passenden Zeilen; ein Klick setzt
  die Schreibmarke auf die passende Zeile. Zeigt das Fenster einen anderen
  Text, folgt die Übersetzung nicht mehr und sagt das; kommt der Text
  zurück, folgt sie wieder.
- **Zielsprache** oben im Bereich: eine Liste gängiger Sprachen, oder jede
  andere eintippen (*Schweizerdeutsch*, *Einfaches Deutsch*, ...). Die Wahl
  bleibt gespeichert und gilt für jede Übersetzung, **bis du sie änderst**;
  eine Änderung übersetzt denselben Text neu. **Translate** übersetzt, was
  jetzt ausgewählt ist, **Stop** bricht eine laufende Übersetzung ab.
- **Auch Bilder:** Bei einem kopierten Bild (Screenshot, Foto eines
  Schilds) ohne Text liest Claude den Text im Bild und übersetzt ihn, eine
  Zeile pro Zeile im Bild, Blöcke durch Leerzeilen getrennt. Ein markierter
  Bildausschnitt übersetzt nur diesen Ausschnitt. Große Bilder werden
  vorher auf höchstens 2576 Pixel pro Kante verkleinert; die Übersetzung
  scrollt nicht mit dem Bild.
- **Neuer Text oder ein neues Bild aus der Zwischenablage wird neu
  übersetzt**, solange das Fenster die Zwischenablage überwacht und die
  Übersetzung offen ist, aber nur, wenn das Fenster **im Vordergrund** ist,
  um die Kosten zu schonen. Was kopiert wird, während ClipWatch im
  Hintergrund oder im Tray ist, wird einmal übersetzt, sobald du das
  Fenster nach vorn holst, und zwar nur das Letzte.
- Die Übersetzung **erscheint laufend**, während Claude schreibt; das
  Fenster bleibt bedienbar. Die Statuszeile nennt die Sprache, die Claude
  im Text erkannt hat („from Ukrainian into Deutsch“). Ctrl+C kopiert die markierte Übersetzung, ohne
  Auswahl die ganze.
- **API-Key:** nötig ist ein Key aus der
  [Anthropic Console](https://console.anthropic.com/settings/keys), nach
  Verbrauch abgerechnet, getrennt von einem claude.ai-Abo. **Edit → Claude
  settings** (oder der Knopf im Bereich) nimmt ihn entgegen und legt ihn in
  der **Windows-Anmeldeinformationsverwaltung** deines Kontos ab
  (*ClipWatch/Anthropic API key*), nie in der Einstellungsdatei; ohne
  gespeicherten Key wird die Umgebungsvariable `ANTHROPIC_API_KEY`
  verwendet. Im selben Dialog steht das Modell (Standard
  `claude-opus-5-5`, jede Modell-ID kann eingetippt werden).
- Der Text geht nur an `api.anthropic.com`, wenn du eine Übersetzung
  anforderst.
- **Help → Claude usage and costs** zeigt die Kostenseite der Claude Console
  in der Webansicht eines neuen Fensters, pausiert, damit die Zwischenablage
  sie nicht ersetzt (Monitor clipboard schaltet zurück). Einmal anmelden, die
  Webansicht behält die Sitzung. Ein auf der Seite gewählter Filter, etwa der
  API-Schlüssel von ClipWatch, bleibt fürs nächste Mal. Auch auf der
  Einstellungsseite.

### Fenster
- **Beliebig viele Fenster.** Jedes kann die Überwachung pausieren und
  behält dann seinen Inhalt. Beim Kopieren einer Auswahl pausiert das
  Quellfenster, und die Kopie erscheint in einem anderen Fenster.
- **Editieren im Pausenmodus.** Solange die Überwachung eines Fensters aus
  ist, lässt sich sein Text bearbeiten (mit Rückgängig, Ausschneiden,
  Einfügen). Beim Wiedereinschalten fragt ClipWatch, ob der bearbeitete
  Text in die Zwischenablage soll, die Änderungen verworfen werden oder die
  Überwachung pausiert bleibt.
- **Helles und dunkles Design:** folgt der Windows-Einstellung oder lässt sich
  unter **View → Theme** wählen.
- **Translate** gibt es auch als Button in der Toolbar (Ctrl+Shift+T): die
  Auswahl oder der ganze Text, mit Claude.
- **Touch-Modus** für Tablets und das Surface ohne Tastatur (**View → Touch
  mode**: Automatisch, Ein, Aus). Statt der Menüleiste öffnet ein
  **Menu**-Button ein Panel am linken Rand, wie beim Windows-Rechner: die
  Menüs als große Zeilen, Untermenüs öffnen sich an Ort und Stelle,
  **Settings** und **Exit** fest
  ganz unten. Die Toolbar zeigt große Buttons mit Beschriftung
  darunter, wie Xodo; die Faltebenen sind ein Button mit Flyout. Die Docks
  (Left, Bottom, Right) haben eigene Buttons, solange Platz ist, sonst einen
  **Panels**-Button mit Flyout; was dann noch nicht passt, landet unter
  **More**. Die Splitter der Docks sind breiter, haben in der Mitte einen
  Griff und folgen dem Finger. Such- und Gehe-zu-Zeile-Leiste bekommen
  größere Schrift, Felder und Schalter. Kontextmenüs öffnen sich als Flyouts
  mit großen Zeilen. *Automatisch* schaltet mit dem Tablet-Modus von Windows
  um, etwa wenn die Tastatur des Surface abgenommen wird. Alt und F10 öffnen
  das Panel.
- **Einstellungsseite** (**File → Settings**, Ctrl+,): alle Optionen im Stil
  der Windows-11-Einstellungen, als Karten mit Schaltern; Auswahlen wie
  Design, Touch-Modus oder Tabulatorbreite klappen auf. Bedienbar mit Maus,
  Tastatur und Finger; Esc, Rücktaste oder der Zurück-Button schließen sie.
  Sie zeigt und ändert dieselben Optionen wie die Menüs.
- Fenstergeometrie und alle Ansichtsoptionen bleiben zwischen den Sitzungen
  erhalten.

### Tray, Hotkey und Einzelinstanz
- **Tray-Icon:** Ein Klick blendet alle Fenster aus oder wieder ein.
  Ausgeblendete Fenster überwachen die Zwischenablage weiter.
- **Globaler Hotkey** (Standard **Win+Shift+V**, einstellbar): holt ClipWatch
  aus jeder Anwendung nach vorne. Liegt ClipWatch schon vorne, blendet er es
  aus. Ist die Kombination bereits vergeben, sagt der Dialog das, und die
  alte bleibt aktiv.
- **Tray-Balloon:** Liegt ClipWatch im Tray, meldet eine Benachrichtigung jede
  Änderung der Zwischenablage (*Text*, *Image*, *1 file* …) und erinnert an
  den Hotkey. Ein Klick darauf öffnet das Fenster. Die Benachrichtigung ist
  stumm und enthält nie den Inhalt der Zwischenablage selbst.
- **Optionen im Menü File:**

  | Option | Wirkung |
  |---|---|
  | Hide to tray (Ctrl+H) | Blendet alle Fenster in den Tray aus. |
  | Allow only one instance | Ein zweiter Start holt stattdessen die laufende Instanz nach vorne. |
  | Start in tray | Startet nur mit dem Tray-Icon. |
  | Minimize to tray | Ein minimiertes Fenster wandert in den Tray statt in die Taskleiste. |
  | Close to tray | Schließen des letzten Fensters (×, Alt+F4, Ctrl+W …) blendet es aus. Beendet wird nur über **Exit**. |
  | Tray balloon on clipboard change | Schaltet die Benachrichtigung ein oder aus. |
  | Global hotkey… | Ändert den Hotkey oder schaltet ihn ab. |

### Updates
ClipWatch bemerkt ein neueres Release oder einen neueren Build und bietet an,
darauf zu wechseln.

- **Wo es sucht**, wird pro Maschine unter **Help → Check for updates…**
  (auch **Updates…** in **Help → About**, das zeigt, wann der laufende Build
  gelinkt wurde) eingestellt. Leer (oder `github`) heißt: das **neueste Release
  auf GitHub** ([kokolorix/ClipWatch](https://github.com/kokolorix/ClipWatch/releases)).
  Stattdessen kann die Quelle ein Ordner sein (z. B. der Deploy-Ordner auf
  pCloud Drive, `P:\Sachen\SW\Tools\ClipWatch` oder sein Unterordner `x64`;
  wer aus dem Ordner aktualisieren will, aus dem ClipWatch läuft, trägt diesen
  ein), ein **pCloud-Freigabelink** auf diesen Ordner oder die URL einer
  `ClipWatch.version.json`. Die Quelle liegt in der Windows-
  Anmeldeinformationsverwaltung (`ClipWatch/Update source`, pro Maschine),
  nicht in `window.json`.
- **GitHub-Releases:** Ein Release ist neuer, wenn die Version in seinem Tag
  (`Version1.0.0.240`) größer ist als die laufende. **Update and restart** lädt
  das ZIP für die laufende Plattform (x64 oder ARM64), prüft es gegen das
  SHA-256, das GitHub veröffentlicht, und gegen den Marker darin (Größe,
  SHA-256, Link-Zeit, Prozessor), ersetzt `ClipWatch.exe`, `ClipWatch.pdb` und
  `ClipWatch.version.json` (jeweils über `.new`/`.old`) und startet neu.
  **Release page** öffnet das Release im Browser, für die Notizen oder einen
  Download von Hand, z. B. wenn ClipWatch aus einem Ordner läuft, in den es
  nicht schreiben darf.
- **Was es vergleicht (Ordner, Link):** Der Release-Build schreibt `ClipWatch.version.json`
  neben die EXE (Version, Branch, Commit, Link-Zeit, SHA-256). Ein Build mit
  späterer Link-Zeit ist neuer, auch bei gleicher Versionsnummer. Ohne Marker
  geht ein lokaler Ordner trotzdem: Die Version wird dann aus der dortigen
  `ClipWatch.exe` gelesen.
- **Wann:** 20 s nach dem Start, danach alle sechs Stunden bei GitHub, alle
  10 Minuten bei einem Ordner und stündlich bei einem Link. Ein neuerer Build
  wird einmal per Tray-Balloon gemeldet (Klick öffnet den Dialog), und das
  Help- und das Tray-Menü zeigen *Update to …*. Die regelmäßige Prüfung lässt
  sich im Update-Dialog, unter **Help → Check for updates automatically** oder
  auf der Einstellungsseite abschalten (`checkForUpdates` in `window.json`).
- **Update and restart aus Ordner oder Link:** Ist die Quelle der Ordner, aus dem ClipWatch läuft,
  startet es nur neu. Sonst kopiert oder lädt es die neue `ClipWatch.exe`,
  prüft Größe, SHA-256 und Link-Zeit, tauscht sie aus (die alte wird zu
  `ClipWatch.exe.old` und nach dem Neustart gelöscht) und startet neu. Die
  neue Instanz wartet, bis die alte ihre Einstellungen gespeichert hat.
- **Quelle = eigener Ordner auf pCloud Drive:** pCloud ersetzt die EXE erst,
  wenn kein Prozess sie mehr geladen oder geöffnet hat. Eine Kopie in
  `%TEMP%` (mit `%TEMP%` als aktuellem Ordner) wartet deshalb auf das Ende
  des alten Prozesses und beobachtet die Datei nur über das
  Verzeichnislisting (Größe, Änderungszeit), ohne sie zu öffnen; erst nach
  einer Änderung, die zwei Sekunden stabil bleibt, liest sie einmal die
  Link-Zeit. Dauert es länger als ein paar Sekunden, zeigt ein Dialog die
  Wartezeit, mit **Start the current file now** und **Cancel**. Ein Zeitlimit
  gibt es nicht. Die neue Instanz wartet auf das Ende der Kopie und löscht sie.

## Tastenkürzel

| Tasten | Befehl |
|---|---|
| Win+Shift+V *(einstellbar)* | ClipWatch von überall zeigen / ausblenden |
| Ctrl+M | Überwachung an/aus (dieses Fenster) |
| Alt+Links / Alt+Rechts, Zurück-/Vorwärts-Taste von Maus und Tastatur | Zwischenablage-Verlauf (Win+V): zurück zum älteren / vor zum neueren Eintrag; in der Webseiten-Ansicht navigieren sie in der Seite |
| Ctrl+, | Einstellungsseite |
| Ctrl+N / Ctrl+W | Neues Fenster / Fenster schließen |
| Ctrl+Q | ClipWatch beenden (alle Fenster) |
| Ctrl+H | In den Tray ausblenden |
| Ctrl+C, Ctrl+Ins | Auswahl kopieren |
| Ctrl+A | Alles markieren |
| Ctrl+S / Ctrl+E | Zwischenablage speichern / Ordner der Dateien öffnen |
| Ctrl+Shift+F | JSON, XML, CSV formatieren; Base64 und Rich Text als Seiten oder Bild; Markdown und HTML als Webseite |
| Ctrl+Shift+W | Webadressen als Seite zeigen (ein/aus) |
| Alt+Links / Alt+Rechts / F5 | Zurück, vor, neu laden in der Webseiten-Ansicht |
| Ctrl+Shift+A / Ctrl+Shift+C | Inhalt von String oder XML-Element auswählen / kopieren |
| Ctrl+Shift+B | Als Base64 kopieren |
| Ctrl+G | Neue GUID kopieren |
| Ctrl+Shift+Q | XPath-Filter: öffnen, Fokus, schließen (darin: Ctrl+Space schlägt vor, Enter merkt den Ausdruck, Escape zurück zum Text) |
| Ctrl+Shift+X | XPath des XML-Elements oder JSON-Werts am Cursor in den Filter |
| Ctrl+Shift+T | Auswahl oder ganzen Text mit Claude übersetzen |
| Ctrl+Shift+E | Explorer: öffnen, Fokus, schließen (darin: Ctrl+C kopiert die Auswahl als Dateien, Ctrl+F in seinen Feldern springt in die Suche, im Baum sucht es in der gezeigten Datei, F5 liest den Baum neu) |
| Ctrl+B / Ctrl+J / Ctrl+Alt+B | Linken / unteren / rechten Dock-Rand ein- oder ausschalten |
| Alt+Z | Zeilenumbruch |
| Ctrl+F, F3, Shift+F3 | Suchen, nächster, voriger Treffer |
| Alt+L (in der Suchleiste) | Nur Zeilen mit Treffern zeigen |
| Alt+G | Gehe zu Zeile |
| Alt+0 / Alt+Shift+0 | Alles zuklappen / aufklappen |
| Alt+1 … Alt+5 | Ebene 1 … 5 zuklappen |
| Ctrl++ / Ctrl+- / Ctrl+0, Ctrl+Mausrad | Zoom vergrößern / verkleinern / zurücksetzen |
| Ctrl+R / Ctrl+Shift+R | Bild nach rechts / links drehen |

**Help → About** listet alle Kürzel. Die Liste wird aus der
Accelerator-Tabelle erzeugt und ist deshalb immer vollständig.

## Voraussetzungen

- Windows 10 (1607) oder neuer, x64, ARM64 oder x86.
- Zum Bauen: Visual Studio 2026 (Toolset v145) mit der Workload
  *Desktopentwicklung mit C++*.
- Für den XPath-Filter (optional, nur x64): das
  [SaxonC-HE-13.1.1-SDK](https://www.saxonica.com/download/c.xml) und zur
  Laufzeit das Visual C++ 2015–2022 Redistributable (x64).

## Bauen

```text
git clone https://github.com/kokolorix/ClipWatch.git
```

1. `ClipWatch.slnx` in Visual Studio öffnen.
2. Konfiguration (Debug/Release) und Plattform (x64, ARM64 oder Win32)
   wählen.
3. Bauen. Zuerst entstehen Scintilla, Lexilla und lunasvg als statische
   Bibliotheken aus den Quellen in `ThirdParty/`. Sie werden in `ClipWatch.exe`
   gelinkt. Das WebView2-SDK kommt aus NuGet (`packages.config`, von Visual
   Studio nach `packages/` wiederhergestellt); sein Loader wird statisch
   gelinkt.

Das Ergebnis ist eine einzige, eigenständige `ClipWatch.exe`.

Ein Release-Build schreibt zudem `ClipWatch.version.json` daneben
(`Tools/WriteBuildInfo.ps1`). Existiert
`P:\Sachen\SW\Tools\ClipWatch\<Plattform>`, verteilt `Tools/Deploy.ps1`
dorthin. Zuerst beendet es ein ClipWatch, das aus diesem Ordner läuft (es
bittet um Schließen und beendet es nach 5 s hart). Dann kopiert es die EXE,
ihre `ClipWatch.pdb` und die Log-Skripte, mit Wiederholungen, solange die
Datei noch gesperrt ist, und den Marker zuletzt. Mit der PDB löst ein
Debugger oder die Analyse eines Crash-Dumps die Symbole genau dieses Builds
auf; fehlt sie, warnt der Build (`DEPLOY002`) und entfernt eine veraltete
PDB aus dem Deploy-Ordner. Lässt sich eine Datei nicht schreiben, schlägt
der Build fehl. Den Marker liest die Update-Prüfung, siehe
[Updates](#updates).

### GitHub-Release
Das Hilfsprojekt **Release** (`release/Release.vcxproj`, im Ordner *Tools*
der Solution) wird nur auf Wunsch gebaut: Rechtsklick → Build. Es baut
`ClipWatch.vcxproj` in Release für x64 und ARM64, egal welche Konfiguration
gewählt ist; danach packt `Tools/PublishRelease.ps1` jede Plattform in
`ClipWatch.Version.<Version>.<Plattform>.zip` (Ordner `<Plattform>/` mit
`ClipWatch.exe`, `ClipWatch.pdb` und `ClipWatch.version.json`, so wie das
Update es erwartet), legt das Tag `Version<Version>` auf dem gebauten Commit
an und das Release *Version &lt;Version&gt;* mit `release/ReleaseNotes.md` als
Text (`{version}` wird ersetzt) und den ZIPs als Assets. Die ZIPs bleiben in
`ClipWatch\release\`.

1. `release/ReleaseNotes.md` schreiben, committen und pushen.
2. Das Projekt **Release** bauen.

Ein Arbeitsbaum mit Änderungen, ein Commit, der noch nicht auf GitHub ist,
oder ein schon vorhandenes Tag brechen ab. Nötig ist die
[GitHub CLI](https://cli.github.com), angemeldet mit `gh auth login`.
`msbuild release\Release.vcxproj -p:ReleaseDraft=true` legt einen Entwurf
an, den die Update-Prüfung erst sieht, wenn er veröffentlicht ist.
`saxonc-core-he.dll` wird nicht gepackt; eine vorhandene Kopie neben
`ClipWatch.exe` lässt das Update in Ruhe.

### XPath-Filter (optional)
SaxonC ist etwa 100 MB groß und nicht im Repository. Das SDK wie in
`ThirdParty/README.md` beschrieben nach `ThirdParty/saxonc/` entpacken und
für x64 bauen: die Build-Ausgabe meldet *XPath filter: with SaxonC-HE*,
SaxonCs C++-API wird aus den Quellen des SDK mitkompiliert, und
`saxonc-core-he.dll` wird neben `ClipWatch.exe` kopiert. Beide gehören beim
Verteilen zusammen. Eine solche `ClipWatch.exe` enthält SaxonCs C++-API
unverändert (MPL 2.0); deren Quellen sind Teil des SDK von saxonica.com. Ohne SDK sowie für ARM64 und Win32 entsteht ClipWatch ohne
XPath-Engine.

### Dokumentation (optional)
Ein Custom-Build-Schritt erzeugt die Entwicklerdoku mit
[Doxygen](https://www.doxygen.nl) aus `ClipWatch.dox`. Die Hauptseite ist
`mainpage.md`. Die Diagramme stehen als PlantUML-Blöcke im Markdown. Dafür
braucht es Java, und `PLANTUML_JAR_PATH` muss auf
`Tools/plantuml-java8-SNAPSHOT.jar` zeigen.

## Einstellungen und Logs

| Was | Wo |
|---|---|
| Einstellungen (Fenstergeometrie, Ansicht, Tray-Optionen, Hotkey, XPath-Verlauf, die Wurzeln des Explorers, Sprache und Modell der Übersetzung und wo die Werkzeuge angedockt sind) | `%LOCALAPPDATA%\ClipWatch\window.json` |
| Logs (tab-getrennt, die letzten zehn Läufe) | `%LOCALAPPDATA%\ClipWatch\Logs\` |
| Update-Quelle dieser Maschine | Windows-Anmeldeinformationsverwaltung, generische Anmeldeinformation `ClipWatch/Update source` |

Jede Option wird beim Umschalten sofort gespeichert. `window.json` ist
normales JSON und lässt sich auch von Hand bearbeiten. Der Hotkey steht dort
zum Beispiel als lesbarer Text:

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

**Help → Open log** öffnet das aktuelle Log.

## Aufbau

| Pfad | Inhalt |
|---|---|
| `ClipWatch.cpp` | Einstiegspunkt, Nachrichtenschleife, About-Dialog |
| `MainWindow.*` | Hauptfenster: Toolbar, Menüs, Überwachung, Kopier-Ablauf |
| `ContentWindow.*`, `ContentView.*` | Eigene Ansicht für Text, Tabellen, Eigenschaften und Bilder, mit Selektion |
| `CodeWindow.*`, `CodeTouch.cpp`, `CodeStyles.*`, `DfmLexer.*` | Scintilla-Code-Ansicht, ihre Touch-Bedienung, Stile, DFM-Lexer |
| `FilterWindow.*`, `XPathEngine.*` | XPath-Filter; XPath 3.1 mit SaxonC-HE in einem Worker-Thread |
| `DockPane.*`, `DockManager.*` | Bereich, der an einen Rand des Hauptfensters andockt oder schwebt, mit Splitter, Knöpfen in der Kopfzeile und Reitern unten; der Manager entscheidet, in welchen Bereich ein Werkzeug kommt, und schaltet Ränder ein und aus |
| `ExplorerWindow.*`, `ExplorerScan.*`, `ZipArchive.*` | Explorer: Baum aus Ordnern und Archiven, Dateinamenfilter und Textsuche mit regulären Ausdrücken in einem Worker-Thread, ZIP-Leser mit eigenem Inflate |
| `TranslationWindow.*`, `ClaudeApi.*` | Übersetzungsbereich mit synchronem Scrollen; API-Key in der Anmeldeinformationsverwaltung und der gestreamte Messages-API-Request per WinHTTP in einem Worker-Thread |
| `XPathCompletion.*` | Vorschläge im XPath-Filter (Ctrl+Space): Namen des Textes, Achsen, Funktionen, Operatoren |
| `SyntaxHighlighter.*`, `Formatter.*` | Spracherkennung, Tokenizer, Formatieren von JSON/XML/CSV |
| `Clipboard.*`, `ClipboardImage.*`, `FileInspector.*`, `PdfPreview.*`, `RtfPreview.*`, `SvgPreview.*`, `Markdown.*`, `WebPreview.*`, `Base64.*`, `MediaType.*` | Lesen und Schreiben der Zwischenablage, Bilder, Dateianalyse, PDF- und RTF-Seiten, SVG, Markdown nach HTML, Webseiten-Ansicht (WebView2) |
| `TouchMenu.*`, `SettingsPage.*`, `TouchUi.*` | Touch-Modus: Menü-Panel und Flyouts, die Einstellungsseite, ihr gemeinsames Zeichnen und Scrollen |
| `TrayIcon.*`, `GlobalHotkey.*`, `SingleInstance.*` | Tray-Icon und Balloons, globaler Hotkey samt Dialog, Einzelinstanz |
| `Updater.*`, `GitHubRelease.*`, `Credentials.*`, `Tools/WriteBuildInfo.ps1`, `Tools/Deploy.ps1`, `Tools/PublishRelease.ps1`, `release/` | Update-Prüfung (GitHub-Release, Ordner, pCloud-Link), Update-Dialog und Neustart; Werte in der Anmeldeinformationsverwaltung; Versionsmarker und Deploy des Post-Build-Schritts; GitHub-Release veröffentlichen |
| `WindowState.*`, `Json.*`, `Theme.*`, `Log.*` | Einstellungen, JSON-Parser, helles/dunkles Design, Logging |
| `ThirdParty/` | Scintilla 5.5.2, Lexilla 5.5.4 und lunasvg 3.5.0 (Quellen, Lizenzen, Projekte) |

## Fremdbibliotheken

| Bibliothek | Version | Lizenz |
|---|---|---|
| [Scintilla](https://www.scintilla.org) | 5.5.2 | HPND, siehe `ThirdParty/scintilla/License.txt` |
| [Lexilla](https://github.com/ScintillaOrg/lexilla) | 5.5.4 | HPND, siehe `ThirdParty/lexilla/License.txt` |
| [lunasvg](https://github.com/sammycage/lunasvg) mit [plutovg](https://github.com/sammycage/plutovg) | 3.5.0 / 1.3.1 | MIT, siehe `ThirdParty/lunasvg/License.txt` und `ThirdParty/lunasvg/plutovg/License.txt` |
| [SaxonC-HE](https://www.saxonica.com/saxon-c/index.xml) (optional, nicht im Repository) | 13.1.1 | MPL 2.0, siehe `ThirdParty/saxonc/notices/LICENSE.txt` |

Alle sind unverändert enthalten. Von Lexilla werden nur die Lexer gebaut,
die ClipWatch nutzt. Wie man sie aktualisiert oder einen Lexer hinzufügt,
steht in `ThirdParty/README.md`.

## Lizenz

ClipWatch steht unter der [MIT-Lizenz](LICENSE). Scintilla, Lexilla, lunasvg und SaxonC behalten ihre eigenen Lizenzen (siehe oben).
