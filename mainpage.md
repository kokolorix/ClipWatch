# ClipWatch

ClipWatch ist ein kleines Windows-Desktop-Dienstprogramm, das die
Systemzwischenablage überwacht und deren aktuellen Inhalt – Text, Bilder und
kopierte Dateien – im Hauptfenster der Anwendung anzeigt.

## Funktionsübersicht

- Registriert das Hauptfenster als Clipboard-Format-Listener
  (`AddClipboardFormatListener`), um über Änderungen der Zwischenablage
  informiert zu werden.
- Liest bei jeder Änderung den aktuellen Textinhalt
  (`CF_UNICODETEXT`) aus der Zwischenablage aus.
- Liest zusätzlich ein Bild aus: bevorzugt das registrierte Format `PNG`
  (per WIC, verlustfrei mit echter Transparenz), sonst `CF_DIBV5` / `CF_DIB`
  (damit auch `CF_BITMAP`). Es wird einmalig in eine 32-bpp-DIB-Section
  umgewandelt; transparente Bereiche werden mit der Fensterfarbe verrechnet.
- Öffnet die Zwischenablage pro Änderung genau einmal. Hält eine andere
  Anwendung sie noch offen (z. B. ShareX beim Rendern über die
  OLE-Zwischenablage), wird per Timer alle 50 ms erneut versucht, bis zu 2 s.
  Im Debug-Log stehen die vorhandenen Formate, das verwendete Bildformat und
  ggf. der blockierende Prozess.
- Liest kopierte oder ausgeschnittene Dateien (`CF_HDROP`, z. B. aus dem
  Explorer) und untersucht sie in einem Worker-Thread:
  - **Bilddateien** (alles, was ein installierter WIC-Codec dekodiert) werden
    angezeigt, mit Abmessungen, Pixelformat, Codec und Auflösung; die
    EXIF-Orientierung wird berücksichtigt.
  - **Textdateien** werden am Inhalt erkannt (BOM, UTF-16-Heuristik,
    UTF-8-Validierung, Steuerzeichen-Anteil) und in Consolas angezeigt,
    höchstens die ersten 256 KB, mit Encoding, Zeilenzahl und Zeilenenden.
  - **Andere Dateien**: Pfad, Explorer-Typ, zugeordnetes Programm,
    MIME-Typ, Zeitstempel, Attribute, das an der Signatur erkannte Format
    (mit Details zu PE/EXE/DLL, ELF, ZIP-basierten Formaten, WAV, MP4/HEIF),
    Versionsressource, bei Verknüpfungen (`.lnk`) die Angaben aus
    `IShellLinkW` (Ziel, Argumente, Arbeitsverzeichnis, Kommentar,
    Tastenkombination, Fenstermodus, Symbol, „Als Administrator ausführen“),
    alle sichtbaren Shell-Eigenschaften und ein Hexdump der ersten 256 Bytes.
  - **Ordner**: Anzahl Dateien und Unterordner, Größe der enthaltenen Dateien.
  - **Links** (Junction, symbolischer Link, Volume-Mountpoint,
    App-Ausführungsalias): Link-Typ und Ziel aus `FSCTL_GET_REPARSE_POINT`
    auf den Link selbst (`FILE_FLAG_OPEN_REPARSE_POINT`), ohne ihm zu folgen
    (`AddLinkDetails`). Ein symbolischer Link auf eine Datei zeigt den Inhalt
    des Ziels; ist das Ziel nicht erreichbar, steht der Fehler da.
  - Die Shell-Eigenschaften stehen direkt unter der Haupttabelle, der Inhalt
    (Ordnerbaum, ZIP-Baum, PDF-Seiten, Hexdump) darunter, damit ein großer
    Ordnerbaum sie nicht aus dem Blick schiebt.
- Zeigt alles untereinander im Client-Bereich des Hauptfensters an; Bilder
  werden auf die Fensterbreite verkleinert, nie vergrößert.

## Fenster, Toolbar und Selektion

- Beliebig viele Fenster; die Anwendung endet mit dem letzten. Das zuletzt
  geschlossene Fenster bestimmt die Geometrie für den nächsten Start.
- **Tray-Icon** (`TrayIcon`): Ein Klick (oder Enter/Leertaste im
  Infobereich) blendet alle Fenster aus, wenn eines davon zu sehen ist, sonst
  zeigt er alle wieder, minimierte wiederhergestellt, und aktiviert das
  Fenster, das zuvor oben lag. Ausgeblendete Fenster verschwinden auch aus
  der Taskleiste, überwachen die Zwischenablage aber weiter. Rechtsklick:
  Menü *Show/Hide ClipWatch* (fett, wie der Klick) und *Exit*. Das Icon
  gehört einem eigenen, nie sichtbaren Top-Level-Fenster (kein
  Message-Only-Fenster, das bekäme `TaskbarCreated` nicht): nach einem
  Neustart des Explorers wird es neu angelegt. Ein maximiertes Fenster, das
  beim Beenden ausgeblendet ist, wird weiterhin als maximiert gespeichert.
- **Hide to tray** (Menü *File*, Ctrl+H) blendet alle Fenster aus wie ein
  Klick aufs Icon; ohne Tray-Icon ausgegraut. **Start in tray** (Menü
  *File*) startet die nächste Sitzung mit ausgeblendetem Fenster, nur das
  Icon ist zu sehen; es überschreibt den Show-Befehl einer Verknüpfung.
  Konnte das Icon-Fenster nicht angelegt werden, wird das Fenster doch
  gezeigt. Ein so gestartetes, zuletzt maximiertes Fenster erscheint beim
  ersten Zeigen maximiert.
- **Minimize to tray** (Menü *File*): ein minimiertes Fenster (Knopf,
  Systemmenü, Win+↓, Taskleiste) wird ausgeblendet und verschwindet aus der
  Taskleiste; Tray-Icon, Hotkey oder Balloon holen es wieder, im alten
  Zustand (auch maximiert). Betrifft nur dieses Fenster. Erkannt an
  `WM_SIZE`/`SIZE_MINIMIZED`, ausgeblendet per gepostetem `WM_APP + 2`.
- **Close to tray** (Menü *File*): Schließen des letzten Fensters
  (Kreuz, Alt+F4, Systemmenü bzw. Doppelklick aufs Fenstericon, Ctrl+W,
  Taskleiste) blendet es in den Tray aus, statt ClipWatch zu beenden; alle
  Wege enden in `WM_CLOSE`. Beenden nur über *File → Exit* oder *Exit* im
  Tray-Menü (beide zerstören die Fenster direkt) sowie beim Abmelden
  (`WM_ENDSESSION`). Weitere Fenster schließen wie gewohnt. Ohne Tray-Icon
  wirkungslos und ausgegraut.
- **Tray-Balloon**: Sind alle Fenster ausgeblendet und überwacht eines die
  Zwischenablage, meldet ein Balloon am Icon jede Änderung mit der Art des
  Inhalts (*Text*, *Image*, *Text and image*, *1 file*, *1 folder*,
  *n files and folders*, *Other content*) und erinnert an den Hotkey; ein
  Klick darauf zeigt die Fenster. Das Tray-Fenster hat einen eigenen
  Clipboard-Listener, so gibt es auch bei mehreren Fenstern nur einen
  Balloon; schnell aufeinanderfolgende Updates werden über einen Timer
  (300 ms) zusammengefasst, eigene Kopien von ClipWatch ausgelassen. Der
  Balloon ist stumm, beachtet die Ruhezeiten und enthält nie den Inhalt
  selbst (er landet sonst im Benachrichtigungsverlauf). Schalter:
  *File → Tray balloon on clipboard change*.
- **Globaler Hotkey** (`GlobalHotkey`, Standard *Win+Shift+V*): zeigt die
  Fenster aus jeder Anwendung heraus und holt sie nach vorne; liegt bereits
  ein ClipWatch-Fenster vorne, blendet er sie aus. Registriert für das
  Tray-Fenster, also nur mit Tray-Icon. *File → Global hotkey…* (der
  Menüpunkt nennt die aktive Kombination) öffnet einen Dialog mit
  Hotkey-Feld, Kästchen *Win +* und *Enabled*. Ist die Kombination schon
  vergeben (`ERROR_HOTKEY_ALREADY_REGISTERED`), sagt der Dialog das und die
  alte bleibt aktiv; beim Start wird ein Konflikt nur geloggt.
- Toolbar und Menü:
  | Befehl | Kürzel | Wirkung |
  |---|---|---|
  | Global hotkey (Menü *File*) | Win+Shift+V (einstellbar) | Fenster zeigen bzw. ausblenden, systemweit. |
  | Hide to tray (Menü *File*) | Ctrl+H | Blendet alle Fenster aus; Klick aufs Tray-Icon zeigt sie wieder. |
  | Monitor clipboard | Ctrl+M | Überwachung dieses Fensters an/aus; beim Einschalten wird der aktuelle Inhalt geholt. Pausierte Fenster tragen „– paused“ im Titel. |
  | Clipboard history > Back / Forward (Menü *View*, Toolbar *Older* / *Newer*) | Alt+Links / Alt+Rechts, Zurück-/Vorwärts-Taste von Maus und Tastatur | Hat die Webseiten-Ansicht den Fokus, navigieren dieselben Tasten in der Seite. Blättert im Zwischenablage-Verlauf von Windows (Win+V): der ältere bzw. neuere Eintrag wird wieder zum Inhalt der Zwischenablage und erscheint wie jede andere Änderung, mit allen Ansichten. Ein pausiertes Fenster folgt vorher wieder der Zwischenablage. Der Titel zeigt die Stelle, z. B. „– history 3 of 12“. Die Reihenfolge bleibt während des Blätterns fest; eine neue Kopie beginnt wieder beim neuesten Eintrag. Ist der Verlauf in Windows aus, bietet der Befehl an, *Einstellungen > System > Zwischenablage* zu öffnen. |
  | New window | Ctrl+N | Öffnet ein weiteres, um eine Titelleiste versetztes Fenster. |
  | Copy | Ctrl+C, Ctrl+Ins | Kopiert die Selektion. |
  | Select all | Ctrl+A | Markiert den ganzen Text. |
  | Close window | Ctrl+W | Schließt dieses Fenster. |
  | Exit (Menü *File*) | Ctrl+Q | Beendet ClipWatch mit allen Fenstern. |
  | Format | Ctrl+Shift+F | JSON/XML einrücken, CSV als Tabelle, eine Zeile mit `;`/`\|`/`,`-Liste (z.B. PATH) auf Zeilen verteilen (siehe unten). |
  | Wrap | Alt+Z | Automatischer Zeilenumbruch an/aus. |
  | Find | Ctrl+F, F3, Shift+F3 | Suchleiste der Code-Ansicht (siehe unten). |
  | Go to line (Menü *Edit*) | Alt+G | Gehe zu Zeile in der Code-Ansicht (siehe unten). |
  | Minimap (Menü *View*) | – | Minimap der Code-Ansicht ein/aus. |
  | Status bar (Menü *View*) | – | Statuszeile der Code-Ansicht ein/aus. |
  | Show symbol (Menü *View*) | – | Leerzeichen/Tabs, Zeilenenden, nicht druckbare Zeichen, Steuerzeichen, alle Zeichen, Einrückungslinien, Umbruchsymbol der Code-Ansicht ein/aus (siehe unten). |
  | Tab size (Menü *View*, Klick auf *Tab size* in der Statuszeile) | – | Tabulatorbreite der Code-Ansicht, 1 bis 8 Spalten, Standard 3. |
  | Fold all / Unfold all (Menü *View*) | Alt+0 / Alt+Shift+0 | Alle Blöcke der Code-Ansicht zu- bzw. aufklappen. |
  | 1 … 5 (Menü *View → Fold level*) | Alt+1 … Alt+5 | Ebene n der Code-Ansicht zu-/aufklappen (Umschalter, siehe unten). |
  | Toolbar labels (Menü *View*, Rechtsklick auf die Toolbar) | – | Beschriftungen der Toolbar ein/aus. |
  | Zoom in / Zoom out / Reset zoom (Menü *View*) | Ctrl++ / Ctrl+- / Ctrl+0, auch Ziffernblock; Ctrl+Mausrad | Schrift der Code-Ansicht vergrößern, verkleinern, zurück auf 100 %. *Reset zoom* zeigt den aktuellen Faktor, z. B. „Reset zoom (120 %)“. |
- **Kopieren** schaltet zuerst die Überwachung des Fensters ab, damit es die
  Quelle weiter zeigt, und legt die Selektion in die Zwischenablage. Überwacht
  bereits ein anderes Fenster die Zwischenablage, zeigt dieses den kopierten
  Inhalt (es wird nach vorne geholt, der Fokus bleibt); nur sonst öffnet sich
  ein versetztes neues Fenster dafür.
- **Text** wird per Ziehen markiert (auch über mehrere Blöcke, mit
  Auto-Scroll am Rand), Shift+Klick erweitert, Doppelklick markiert ein Wort,
  Escape hebt auf. Eigenschaftstabellen werden als `Label<TAB>Wert` kopiert.
- Auf **Bildern** spannt Ziehen ein Rechteck auf (Größe in Bildpixeln wird
  angezeigt); kopiert wird der Ausschnitt in Originalauflösung als 24-bpp
  `CF_DIB`.
- Quelltexte enthalten nur ASCII; Sonderzeichen in Literalen stehen als
  `\uXXXX`-Escape, weil MSVC Dateien ohne BOM in der ANSI-Codepage liest.
- Der Text wird selbst umgebrochen (`ContentView`), weil die Selektion die
  Position jedes Zeichens braucht: Umbruch an Leerzeichen, Tabs, `-`, `\`,
  `/`, `,` und `;`; überlange Wörter werden hart umgebrochen.
- **Wrap** (Toolbar, *View*, Alt+Z, standardmäßig an) schaltet den Umbruch
  ab: Zeilen laufen dann über die Fensterbreite hinaus, ein horizontaler
  Scrollbalken erscheint, Tabellenspalten behalten ihre natürliche Breite.
  Horizontal gescrollt wird mit Shift+Mausrad, dem Neige-Rad
  (`WM_MOUSEHWHEEL`) oder den Pfeiltasten links/rechts; beim Markieren
  scrollt der Rand in beide Richtungen mit. Überschriften brechen immer um.
- Der **About-Dialog** listet alle Tastenkürzel. Die Fensterbefehle kommen
  zur Laufzeit aus der Accelerator-Tabelle (benannt nach ihren Menüeinträgen,
  in Menü-Reihenfolge), die übrigen Tasten (Suchleiste, Markieren, Scrollen)
  stehen als feste Liste in `FillShortcutList`.
- Die Toolbar-Symbole stammen aus *Segoe Fluent Icons* bzw. *Segoe MDL2
  Assets* und sind damit DPI-unabhängig; fehlt beides, zeigt sie nur Text.
  Die Ziffern der Ebenen-Knöpfe werden in fetter *Segoe UI* gezeichnet.
- **Toolbar labels** (*View* oder Rechtsklick auf die Toolbar, gespeichert)
  blendet die Beschriftungen aus; die Toolbar zeigt dann nur Symbole mit
  Tooltip (`TBSTYLE_EX_MIXEDBUTTONS`, `BTNS_SHOWTEXT` je Knopf). Ohne
  Symbol-Schrift bleibt die Beschriftung immer sichtbar.

## Code-Ansicht (Scintilla)

- Ist im Inhalt genau **ein Text- oder Code-Block** – der Clipboard-Text oder
  der Inhalt einer kopierten Textdatei, nicht als Tabelle gezeigt –, zeigt
  ihn `CodeWindow` mit [Scintilla](https://www.scintilla.org) statt
  `ContentView`. Was es sonst zu zeigen gibt (Dateiname und Eigenschaften,
  ein Bild), steht darüber, so hoch wie nötig, aber höchstens 40 % der Höhe.
  Bei mehreren Text-Blöcken (mehrere Textdateien, Text und Datei) bleibt alles
  in der bisherigen Ansicht.
- **Zeilennummern**, **Falten** über den Rand (Klick auf ⊟/⊞, Alt+0 bzw.
  Alt+Shift+0 für alle Blöcke, zugeklappte Blöcke zeigen „…“),
  Klammer-Paare werden markiert, ein markiertes Wort ebenso alle weiteren
  Vorkommen (grün). Die Faltpunkte liefern die Lexilla-Lexer.
- **Ebenen falten**: die Knöpfe *1* … *5* der Toolbar (Alt+1 … Alt+5,
  *View → Fold level*) klappen alle Blöcke einer Verschachtelungstiefe zu
  bzw. wieder auf; die äußersten Blöcke sind Ebene 1. Mehrere Ebenen lassen
  sich kombinieren, gedrückte Knöpfe zeigen die zugeklappten Ebenen. Knöpfe
  für Ebenen, die der aktuelle Text nicht hat, sind gesperrt. Die Auswahl
  (Bitmaske, `CodeWindow::SetFoldedLevels`) wird gespeichert und auf jeden
  neuen Inhalt und beim nächsten Start wieder angewandt; von Hand geklappte
  Blöcke werden dabei zurückgesetzt. *Fold all* / *Unfold all* setzen alle
  bzw. keine Ebene. Die Tiefe eines Blocks ist die Zahl der Blöcke, in denen
  er steckt, plus eins – nicht die Faltstufe des Lexers selbst: Python und
  YAML falten nach Einrückung und liefern als Stufe die Spalte (0, 4, 8 …).
- **Minimap** rechts (Klasse `MiniMap`, wie im CbprojEditor): der Text in
  Kleinstschrift, ohne ausgeblendete Zeilen, der sichtbare Teil hellblau
  hinterlegt, Suchtreffer orange. Die Schrift wächst mit der Breite: wird die
  Minimap breiter, zeichnet sie den Text neu und größer. Gescrollt wird wie in
  Visual Studio Code: Ziehen am hinterlegten Teil geht durch den ganzen Text,
  wie lang er auch ist, und die Minimap wandert pixelweise mit; ein Klick
  daneben springt zuerst dorthin. Das Mausrad scrollt den Editor. Die Minimap
  zeichnet den Text selbst (DirectWrite, Consolas) in Kacheln zu 32 Zeilen, die
  sie beim Scrollen nur kopiert, und liest Text und Stile direkt aus dem
  Editor. Ein-/ausblenden über
  *View → Minimap*, die Wahl wird gespeichert. Die Breite lässt sich wie in
  Notepad++ (Document Map) mit der Maus am linken Rand der Minimap ziehen
  (30 … 600 px bei 96 DPI); sie gilt für alle Code-Ansichten, auch die des
  XPath-Filters, und wird als `view.miniMapWidth` gespeichert
  (`CodeWindow::SetMiniMapWidth`, Meldung `WM_CODE_MINIMAP_WIDTH_CHANGED`).
- **Symbole** (*View → Show symbol*, wie in Notepad++), nur im Editor, nicht
  in der Minimap; `CodeWindow::SetSymbols` mit `SymbolOptions`, umgesetzt von
  `ApplySymbols` (CodeStyles.cpp):
  - *Show space and tab*: Leerzeichen als Punkte, Tabs als Pfeile
    (`SCI_SETVIEWWS`);
  - *Show end of line*: Zeilenenden als Kästchen `CR`, `LF`, `CRLF`
    (`SCI_SETVIEWEOL`);
  - *Show non-printing characters*: unsichtbare Unicode-Zeichen als Kästchen
    mit dem Kürzel ihres Namens, z. B. `NBSP` (U+00A0), `SHY`, `ZWSP`
    (U+200B), `ZWJ`, `LRM`/`RLM`, `LRE` … `PDI`, `NNBSP`, `WJ`, `IDSP`
    (U+3000), `ZWNBSP` (BOM, U+FEFF) – dieselbe Liste wie Notepad++;
  - *Show control characters & Unicode EOL*: die C0- und C1-Steuerzeichen
    (außer Tab, CR, LF), DEL sowie LS und PS (U+2028/2029) als Kästchen wie
    `SOH`, `ESC`, `NEL`; ausgeschaltet nehmen sie keinen Platz ein (Darstellung
    als Zero Width Space, wie Notepad++). NUL bleibt sichtbar, weil Scintilla
    es über die API nicht ansprechen lässt; ungültige UTF-8-Bytes bleiben
    immer als `xHH` sichtbar;
  - *Show all characters*: angehakt, wenn die vier obigen an sind; schaltet
    sie zusammen an bzw. (wenn angehakt) aus;
  - *Show indent guide*: gepunktete Einrückungslinien (`SC_IV_LOOKBOTH`);
  - *Show wrap symbol*: Pfeil am Ende umbrochener Zeilen bei *Wrap*.

  Symbole, Kästchen und Linien haben eigene Theme-Farben (`Palette::symbol`,
  `Palette::indentGuide`). Standard ist das bisherige Verhalten: nur
  Steuerzeichen und Umbruchsymbol an. Die Wahl wird gespeichert
  (`view.showSpaceTab`, `showEndOfLine`, `showNonPrinting`, `showControlChars`,
  `showIndentGuide`, `showWrapSymbol`) und gilt auch für neue Filterfenster.
- **Statuszeile** unter dem Text, von `CodeWindow` selbst gezeichnet (Farben
  des Themes): links die Cursorposition (`Ln 6, Col 1`) oder Anfang und Ende
  der Markierung mit Anzahl Zeichen und Zeilen
  (`Ln 4, Col 1 – Ln 5, Col 23   (55 characters, 2 lines)`), bei mehreren
  Markierungen (Rechteck, Ctrl+Klick) über alle zusammen; rechts die
  Tabulatorbreite, die Sprache und ganz rechts der Zoom (`Zoom 120%`, wie im
  LogViewer; bei 100 % grau). Ein Klick auf den Zoom öffnet ein Menü mit
  *Zoom in*, *Zoom out* und 50/75/100/150/200 % (in ganze Punkte gerundet,
  bei 9 pt werden aus 75 % also 78 %); erst nach der Doppelklickzeit, denn ein
  Doppelklick setzt den Zoom wie Ctrl+0 zurück (`CS_DBLCLKS`, Timer
  `kZoomMenuTimer`). Die Anzeige folgt jeder Änderung über `SCN_ZOOM`, also
  auch Ctrl+Mausrad und Pinch. Ein Klick auf die Sprache schickt
  `WM_CODE_LANGUAGE_MENU`; das Hauptfenster zeigt eine Kopie seines Menüs
  *Language* darüber (nur dort, `SetLanguageMenu`; Filter- und
  Übersetzungsfenster haben keine Sprachwahl). Ein Klick auf *Tab size* öffnet die
  Breiten 1 bis 8 (wie *View → Tab size*, Standard 3); die Wahl meldet
  `CodeWindow` mit `WM_CODE_TAB_WIDTH_CHANGED`, das Hauptfenster speichert sie
  (`view.tabWidth`). Ein-/ausblenden über *View → Status bar*
  (`view.statusBar`). Spalten und Zeichen zählen Unicode-Zeichen
  (ein Tab ist eins, CR+LF zwei); eine Markierung, die am Zeilenanfang endet,
  zählt diese Zeile nicht mit. Damit das Zählen auch bei sehr großen
  Markierungen schnell bleibt, führt Scintilla einen Zeichenindex
  (`SCI_ALLOCATELINECHARACTERINDEX`, UTF-32).
- **Zoom** (Ctrl+Mausrad, Ctrl++ / Ctrl+- / Ctrl+0, *View*): Scintilla
  addiert den Zoom in Punkten zur Schriftgröße (−10 … +60, Minimap
  unverändert, ihre Schrift folgt der Breite); *Reset zoom* zeigt den Faktor in Prozent relativ zur normalen
  Größe. Jede Änderung, auch per Mausrad, meldet `CodeWindow` mit
  `WM_CODE_ZOOM_CHANGED`; das Hauptfenster speichert sie (`view.zoom`), neue
  Fenster und der nächste Start übernehmen sie. Auf dem Touchscreen zoomt
  ein Pinch (siehe *Touch wie im Browser*). Im Bildbereich (`ContentWindow`,
  der keine `WM_POINTER`-Meldungen behandelt) kommt der Pinch als
  `WM_GESTURE`/`GID_ZOOM`: `ZoomImagesTo` setzt den Faktor stufenlos auf
  Startfaktor × Abstand / Startabstand, um den Punkt zwischen den Fingern;
  andere Gesten bleiben bei Windows.
- **Suchleiste** (Ctrl+F, auch Toolbar *Find*; der Toolbar-Button ist
  gedrückt, solange sie offen ist, und schließt sie beim nächsten Klick,
  `WM_CODE_FIND_CHANGED` hält ihn aktuell): ein markiertes Wort wird zum
  Suchtext; gesucht wird beim Tippen. Schalter *Aa* (Groß/klein, Alt+C), *W*
  (ganzes Wort, Alt+W), *.\** (regulärer Ausdruck in ECMAScript-Syntax,
  Alt+R). Alle Treffer werden markiert, angezeigt wird „n of m“; Enter bzw.
  F3 springt zum nächsten, Shift+Enter bzw. Shift+F3 zum vorigen Treffer
  (zyklisch, zugeklappte Blöcke öffnen sich), Escape schließt. Ein ungültiger
  Ausdruck wird rot gemeldet. Mehr als 100 000 Treffer werden nicht gezählt.
  Im Touch-Modus (`CodeWindow::ApplyTouchMode`) haben Such- und
  Gehe-zu-Zeile-Leiste eine um 35 % größere Schrift (`m_barFont`) und
  mindestens 40 px (96 DPI) hohe Zeilen mit quadratischen Schaltern.
- **Zeilenfilter** (Schalter *≡* in der Suchleiste, Alt+L): zeigt nur noch
  die Zeilen mit mindestens einem Treffer, mit denselben Optionen wie die
  Suche; ein mehrzeiliger Treffer eines regulären Ausdrucks behält alle seine
  Zeilen. Gefiltert wird bei jeder Eingabe neu, die Zeilennummern bleiben die
  des ganzen Texts, die Suchleiste meldet zusätzlich „k of n lines“. Kopieren
  übernimmt nur die sichtbaren Zeilen. Solange gefiltert wird, sind alle
  Blöcke aufgeklappt, der Faltungsrand ausgeblendet und der Text
  schreibgeschützt; die Minimap zeigt ebenfalls nur die gefilterten Zeilen. Ausschalten,
  ein leeres Suchfeld oder Escape zeigen wieder alle Zeilen und stellen die
  gewählten Faltungsebenen her. Ein Doppelklick in den gefilterten Text zeigt
  den ganzen Text an derselben Stelle (die angeklickte Zeile bleibt in ihrer
  Bildschirmzeile), ein weiterer Doppelklick filtert dort wieder; ein neuer
  Suchtext, der Schalter oder Escape beenden diese Pause. Umgesetzt mit `SCI_HIDELINES` in
  `CodeWindow::UpdateLineFilter`; unabhängig von SaxonC, also auf allen
  Plattformen.
- **Gehe zu Zeile** (Alt+G, *Edit → Go to line*, Kontextmenü): eine Zeile
  unter der Suchleiste mit einem Zahlenfeld, vorbelegt mit der Zeile des
  Cursors, daneben „of n (1–n)“. Beim Tippen scrollt die Zeile in die
  Fenstermitte; Enter setzt den Cursor an ihren Anfang, klappt umgebende
  Blöcke auf und zeigt, falls der Zeilenfilter sie ausblendet, den ganzen
  Text (wie ein Doppelklick); Escape oder × kehrt zur alten Position zurück.
  Eine Zahl außerhalb des Texts wird rot gemeldet.
- Der Text ist schreibgeschützt, solange das Fenster der Zwischenablage folgt.
  Bei pausierter Überwachung ist er editierbar (Ctrl+Z, Ctrl+X, Ctrl+V und im
  Kontextmenü Rückgängig, Ausschneiden, Einfügen, Löschen); die Minimap folgt
  sofort. Beim Wiedereinschalten fragt eine Rückfrage: Ja kopiert den
  bearbeiteten Text in die Zwischenablage, Nein verwirft die Änderungen,
  Abbrechen lässt die Überwachung aus. Klappt das Kopieren nicht, bleibt die
  Überwachung ebenfalls aus. Umschalten von
  Formatierung oder Sprache zeigt den Originaltext neu und verwirft die
  Änderungen. Markieren wie in einem Editor, auch
  Rechteck-Markierung (Alt+Ziehen) und mehrere Markierungen (Ctrl+Klick).
  Kopieren läuft über denselben Ablauf wie in der übrigen Ansicht (Überwachung
  aus, Anzeige im anderen Fenster); Scintillas eigenes Kontextmenü ist durch
  ein eigenes ersetzt, dessen Befehle an das Hauptfenster gehen. Ctrl+C
  kopiert aus der Ansicht mit dem Fokus.
- **Touch wie im Browser** (`CodeTouch.cpp`): Scintilla kennt nur die Maus,
  Windows macht aus einem Finger Mausmeldungen, solange niemand die
  `WM_POINTER`-Meldungen behandelt. Der Subclass des Editors
  (`CodeWindow::OnPointer`) verbraucht sie für `PT_TOUCH`; Maus und Stift
  gehen unverändert an Scintilla. Windows' eigener Press-and-hold-Kreis ist
  mit `SetWindowFeedbackSetting` abgeschaltet.
  - Ein Finger, der sich mehr als 10 px (96 DPI) bewegt, scrollt; beginnt die
    Bewegung deutlich entlang einer Achse, bleibt die andere fest. Vertikal
    scrollt Scintilla zeilenweise (`SCI_SETFIRSTVISIBLELINE`, mit Umbruch in
    Bildschirmzeilen), der Bruchteil wird mitgeführt; seitlich pixelgenau
    (`SCI_SETXOFFSET`, begrenzt auf die Scrollbreite). Beim Loslassen gleitet
    der Text mit der geglätteten Geschwindigkeit weiter und bremst
    exponentiell (Zeitkonstante 325 ms), ein neuer Touch hält ihn an.
  - Tippen wird als Klick an Scintilla geschickt (Cursor, Faltungsrand); ein
    zweites Tippen in der Nähe klickt an dieselbe Stelle, damit Scintilla
    einen Doppelklick erkennt (Wort, Umschalten des Zeilenfilters).
  - 500 ms Liegenbleiben markiert den Lauf gleicher Zeichenklasse unter dem
    Finger (Wort, Satzzeichen oder Leerraum; `SCI_WORDSTARTPOSITION`), in den
    Rändern die Zeile; Weiterziehen erweitert wortweise.
  - Die Greifer (Linie von der Zeile zu einem Kreis darunter, in der
    Akzentfarbe) zeichnet der Subclass nach Scintillas `WM_PAINT` über den
    Text, geglättet per `AlphaBlend`; ihre Lage folgt `SCN_UPDATEUI`. Ziehen
    an einem Greifer setzt dessen Ende (der Abstand des Fingers zur Zeile
    bleibt), über das andere Ende hinaus tauschen sie; am Rand scrollt ein
    Timer zeilenweise mit.
  - Die Touch-Leiste ist ein Geschwister-Fenster über dem Editor (der dafür
    `WS_CLIPSIBLINGS` hat), über der Markierung, sonst darunter; was nicht
    passt, fällt weg und bleibt über **…** (das Kontextmenü) erreichbar. Sie
    nimmt keinen Fokus (`MA_NOACTIVATE`) und verschwindet beim Scrollen.
  - Ein zweiter Finger, solange der erste noch tippt oder scrollt, beginnt
    einen Pinch (`TouchState::Pinching`, `CodeWindow::PinchTo`): die
    Schriftgröße (Punkte inklusive Zoom) folgt dem Verhältnis der
    Fingerabstände, gerundet auf ganze Punkte und begrenzt auf −10 … +60;
    `SCI_SETZOOM` löst `SCN_ZOOM` aus, gespeichert wird also wie beim
    Mausrad. Die Bildschirmzeile unter dem Mittelpunkt beim Beginn bleibt
    unter dem Mittelpunkt, zwei Finger zusammen verschieben also auch.
    Hebt sich einer, endet der Pinch, der andere bleibt bis zum Loslassen
    wirkungslos. Beim Markieren oder Ziehen eines Greifers wird ein zweiter
    Finger ignoriert.
  - **Line**, **Sentence** und **Paragraph** (`CodeWindow::SelectLine`,
    `SelectSentence`, `SelectParagraph`, auch im Kontextmenü): die berührten
    Zeilen; der Satz bis zu „.“, „!“ oder „?“ vor Leerraum (also nicht in
    `3.14` oder `a.b`) innerhalb des Absatzes; der Absatz zwischen
    Leerzeilen (nur Leerraum). Jeweils ohne das letzte Zeilenende.
- **Wrap** und **Format** wirken auch hier; die Schrift ist Consolas in der
  Größe der Systemschrift, gezeichnet mit DirectWrite.
- Scintilla 5.5.2 und Lexilla 5.5.4 liegen als Quellcode unter `ThirdParty/`
  und werden als statische Bibliotheken in die EXE gelinkt (siehe
  `ThirdParty/README.md`). Von Lexilla sind nur die benötigten Lexer dabei.

## Syntax-Highlighting

- Clipboard-Text und der Inhalt kopierter Textdateien werden farbig
  dargestellt, im Stil des C#-ClipboardViewers (FastColoredTextBox):
  Kommentare grün kursiv, Strings braun, Zahlen magenta, Keywords blau;
  bei Markup blaue Klammern, dunkelrote Tag-Namen, rote Attribute mit blauen
  Werten. Hervorgehobener Text wird in Consolas gezeigt.
- Sprachen: JSON (auch JSONC mit Kommentaren und abschließenden Kommas),
  XML, HTML (mit JavaScript in `<script>`), C/C++, C#, JavaScript/TypeScript,
  SQL (T-SQL und ANSI, eingebaute Funktionen wie `COUNT`, `ISNULL` türkis),
  PowerShell, Python, INI, CSV/TSV (Spalten in wechselnden Farben) und
  **Delphi-Formulare** (DFM in Textform, auch Lazarus-LFM und FireMonkey-FMX;
  Endungen `.dfm`, `.lfm`, `.fmx`, `.xfm`), **Batch** (`.bat`, `.cmd`),
  **Markdown** (`.md`, `.markdown`, …), **YAML** (`.yml`, `.yaml`),
  **Pascal/Delphi** (`.pas`, `.dpr`, `.dpk`, `.inc`, `.pp`, `.lpr`) und
  **CSS** (`.css`).
- Erkennung: Wie im ClipboardViewer entscheidet das erste Zeichen über JSON
  (`{`, `[`) und Markup (`<`), führende Kommentare werden übersprungen. Sonst
  zählen typische Zeilen (`#include`, `using System;`, `SELECT … FROM`,
  `def …:` usw.); gewöhnliche Prosa bleibt Text. Bei Dateien gilt zuerst die
  Endung.
- SQL wird auch an Skripten erkannt: `CREATE`/`ALTER`/`DROP` von Tabellen,
  Views, Prozeduren usw. (auch `CREATE OR ALTER`), `DECLARE @…`, `SET NOCOUNT`,
  `BEGIN TRAN`, `IF EXISTS (`, `WITH … AS (`, `EXEC`, `GO`, `--`-Kommentare.
  Weil „Select a file from the list“ Prosa ist, braucht SQL mehr Punkte als
  andere Sprachen.
- Ein **DFM** erkennt schon die erste Zeile: `object|inherited|inline Name:
  TKlasse` (optional mit `[n]`). Das trifft auch Komponenten, die im
  Formular-Designer kopiert wurden. Gefärbt werden Schlüsselwörter (`object`,
  `end`, `item`, `True`/`False`/`nil`), Komponentenname (dunkelrot), Klasse
  (türkis), Eigenschaften, Strings mit `#13`-Zeichencodes, Zahlen und
  Binärdaten in `{ … }` (grau). Gefaltet wird nach Komponenten, Collection-
  Einträgen (`item … end`), Collections `< … >`, Listen `( … )` und
  Binärdaten – die Ebenen-Knöpfe klappen also Komponenten einer
  Verschachtelungstiefe zu. Binäre DFMs (`TPF0`) werden nicht umgewandelt.
- Erkennung der übrigen Sprachen (Punkte je typischer Zeile, Groß-/Kleinschreibung
  egal, wo die Sprache es auch ist):
  - **Batch**: `@echo off`, `rem`/`::`, `setlocal`, `%~dp0`, `if exist`,
    `for /…`, `goto :…`, `exit /b`, `set X=…`.
  - **Markdown**: Code-Zäune (```` ``` ````), Überschriften (`##` zählt mehr
    als `#`, das auch ein Kommentar sein kann), Links `[…](…)`,
    Tabellen-Trennzeilen `|---|`, `===`-Unterstreichung, Aufgaben `- [ ]`.
  - **YAML**: mindestens zwei `key: value`-Zeilen, und mindestens 70 % aller
    Zeilen sind solche, Listeneinträge, Kommentare oder `---`. So bleibt
    Markdown mit Front-Matter Markdown und Python mit `else:` Python.
  - **Pascal**: `unit …;`, `interface`/`implementation`, `uses`, `= class(`,
    `procedure …;`, `{$…}`, `begin`/`end;`, `:=`.
  - **CSS**: `@media`/`@import`/…, Selektorzeilen (`.x {`, `#y {`,
    `body {`), `!important`, mehrere Deklarationen `name: wert;` mit klein
    geschriebenem Namen.
- Färbung: Batch – Kommentare, Labels, `@`, `%var%`/`%%i`/`!var!`, Befehle
  (nach `echo` ist der Rest Text). Markdown – Überschriften (in der
  Code-Ansicht fett), Listen- und Zitatzeichen, Code, **fett**/*kursiv*,
  Links. YAML – Schlüssel, Kommentare, Zahlen und Literale (`true`, `null`,
  `yes`, …) als ganzer Wert, Anker/Aliase, Text von Blöcken `|`/`>`. Pascal –
  `//`, `{ }`, `(* *)`, Direktiven `{$…}`, Strings mit `#13`, `$hex`;
  `read`/`write`/`index` usw. sind in der Code-Ansicht nur in
  Property-Deklarationen Schlüsselwörter (Lexillas „smart highlighting“).
  CSS – Selektoren (Element, `.klasse`, `#id`, `:pseudo`, `[attr]`),
  At-Regeln, Eigenschaften, Strings, Kommentare, `!important`; Werte bleiben
  schlicht.
- Menü **Language**: *Automatic* zeigt die erkannte Sprache in Klammern, die
  übrigen Einträge erzwingen eine Sprache für den aktuellen Inhalt. Neuer
  Inhalt wird wieder automatisch erkannt.
- **Format** (Toolbar, *View*, Ctrl+Shift+F, pro Fenster, standardmäßig an):
  JSON und XML werden eingerückt (zwei Leerzeichen, CRLF), CSV/TSV wird als
  Tabelle mit Kopfzeile gezeigt. Die Formatierer (`Formatter.cpp`) rücken nur
  neu ein, statt zu parsen und neu zu schreiben: Kommentare (JSONC), die
  Reihenfolge der Keys, Zahlen- und Escape-Schreibweise und einzelne
  Leerzeilen bleiben erhalten. Nicht wohlgeformter Text wird unverändert
  gezeigt. Kopiert wird der angezeigte Text, aus einer Tabelle als TSV
  (direkt in Excel einfügbar). Tabellen zeigen höchstens 2000 Zeilen.
- CSV wird erkannt, wenn Tab, `;` oder `,` außerhalb von Anführungszeichen in
  mindestens 80 % der ersten Datensätze gleich oft vorkommt (Excel legt Zellen
  tab-getrennt in die Zwischenablage); Kommas brauchen mehr Zeilen, weil auch
  Prosa sie enthält. Bei Tab und `;` zählen auch kürzere Datensätze mit
  mindestens halb so vielen Feldern wie die Kopfzeile, weil Logger und manche
  Exporte leere Felder am Zeilenende weglassen. Beginnen die meisten Zeilen
  mit einem Tab, ist das Einrückung (Code) und keine Tabelle.
- Die Scanner (`SyntaxHighlighter.cpp`) sind handgeschrieben, ohne reguläre
  Ausdrücke, ein linearer Durchlauf pro Text; die Selektion arbeitet
  unverändert über die farbigen Abschnitte.
- In der Code-Ansicht färben die **Lexilla-Lexer** (C++ auch für C# und
  JavaScript, JSON, XML/HTML, SQL, PowerShell, Python, Properties für INI,
  Batch, Markdown, YAML, Pascal, CSS);
  für DFM hat Lexilla keinen passenden Lexer (der Pascal-Lexer hielte die
  Binärdaten in `{ }` für Kommentare und faltet nicht an `object`/`end`),
  daher ein eigener in `DfmLexer.cpp` mit denselben Regeln wie der Scanner.
  `CodeStyles.cpp` bildet jeden ihrer Stile auf eine `TokenKind` ab, so sieht
  ein Text in beiden Ansichten gleich aus; die Schlüsselwörter kommen aus
  denselben Listen (`KeywordList`, für SQL-Funktionen `FunctionList`). CSV hat keinen Lexer und wird aus den
  Läufen der eigenen Scanner gefärbt. Bei XML/HTML gehören die spitzen
  Klammern bei Lexilla zum Tag und sind daher dunkelrot statt blau.

## Aufbau

| Datei | Beschreibung |
|---|---|
| [ClipWatch.cpp](@ref ClipWatch.cpp) | Einstiegspunkt `wWinMain` mit Nachrichtenschleife und der About-Dialog. |
| TrayIcon.h / .cpp | Klasse `TrayIcon`: Icon im Infobereich; Klick zeigt bzw. verbirgt alle Fenster, Menü mit *Exit*. |
| Updater.h / .cpp | Namespace `Updater`: Update-Prüfung in einem Worker-Thread (neuestes GitHub-Release, Ordner, pCloud-Freigabelink über `showpublink`/`getpublinkdownload`, https-URL), Meldung per Tray-Balloon und Menü, Dialog *Updates* (`IDD_UPDATE`), Austausch der EXE (bei GitHub aus dem ZIP des Releases) und Neustart mit `--updated`. |
| GitHubRelease.h / .cpp | Namespace `GitHubRelease`: Antwort von `releases/latest` lesen, Version aus dem Tag, ZIP der Plattform wählen, Versionen feldweise vergleichen. Aus WinAlign und LogViewer übernommen. |
| Credentials.h / .cpp | Namespace `Credentials`: generische Anmeldeinformationen pro Maschine (`CRED_PERSIST_LOCAL_MACHINE`), hier die Update-Quelle `ClipWatch/Update source`. |
| SingleInstance.h / .cpp | Namespace `SingleInstance`: benannter Mutex pro Sitzung; ein zweiter Start bittet bei *Allow only one instance* die laufende Instanz, ihre Fenster zu zeigen, und endet. |
| MainWindow.h / .cpp | Klasse `MainWindow`: Hauptfenster mit Toolbar, Überwachung, Kopier-Ablauf, Clipboard-Retry und Datei-Worker; eine Instanz pro Fenster. |
| ContentWindow.h / .cpp | Klasse `ContentWindow`: Child-Fenster mit Scrolling, Maus-Selektion und Double-Buffering. |
| CodeWindow.h / .cpp | Klasse `CodeWindow`: Scintilla-Editor (schreibgeschützt, bei pausierter Überwachung editierbar) mit Minimap und Suchleiste für einen Text- oder Code-Block. |
| MiniMap.h / .cpp | Klasse `MiniMap`: die Minimap neben dem Editor, gezeichnet mit Direct2D/DirectWrite in Kacheln; Schrift wächst mit der Breite, Scrollen wie in VS Code. Aus CbprojEditor übernommen. |
| CodeTouch.cpp | Touch-Bedienung von `CodeWindow`: Scrollen mit Nachlauf, Markieren per Liegenbleiben, Greifer, Touch-Leiste. |
| DfmLexer.h / .cpp | Eigener Lexilla-Lexer (`LexerModule lmDfm`) für Delphi-Formulare: Färben und Falten. |
| CodeStyles.h / .cpp | Scintilla-Einrichtung: Lexer, Farben, Ränder, Faltsymbole, Indikatoren; `Sci` ruft Scintilla über die Direct-Function. |
| FilterWindow.h / .cpp | Klasse `FilterWindow`: XPath-Filter eines Hauptfensters (Ausdruck mit Verlauf, Eingabeart, Statuszeile, Ergebnis in einem `CodeWindow`); folgt dem Text seines Fensters. |
| DockPane.h / .cpp | Klasse `DockPane`: Bereich mit Kopfzeile, Splitter und Reitern unten, der an einen Rand des Hauptfensters andockt oder in einem eigenen Fenster schwebt, wie die Panels von VS Code; hält eine oder mehrere Seiten (`FilterWindow`, `ExplorerWindow`, `TranslationWindow`). |
| DockManager.h / .cpp | Klasse `DockManager`: die Docks eines Hauptfensters. Höchstens ein angedockter Pane pro Rand, beliebig viele schwebende; ein Werkzeug an einem besetzten Rand wird ein weiterer Reiter. Schaltet Ränder ein und aus (`ShowSide`) und meldet `WM_DOCK_PANE`. |
| ExplorerWindow.h / .cpp | Klasse `ExplorerWindow`: Explorer wie in VS Code, Baum aus Ordnern und ZIP-Archiven mit Dateinamenfilter (Jokerzeichen oder Regex) und Textsuche (Text oder Regex, Aa, ganzes Wort), Baum oder flache Liste, Mehrfachauswahl; meldet die Auswahl mit `WM_EXPLORER_OPEN` / `WM_EXPLORER_COPY` ans Hauptfenster. |
| ExplorerScan.h / .cpp | Namespace `ExplorerScan`: Filter und Suche des Explorers in einem Worker-Thread (`std::wregex`, ECMAScript), auch in Archiven; liefert Treffer in Paketen. Ohne Fenster. |
| ZipArchive.h / .cpp | Namespace `Zip`: liest das zentrale Verzeichnis (ZIP64, SFX), entpackt Einträge mit eigenem Inflate (RFC 1951) samt CRC-Prüfung, baut den Baum und entpackt für das Hauptfenster in `%TEMP%\ClipWatch\<pid>` (`ExtractToTemp`). |
| TranslationWindow.h / .cpp | Klasse `TranslationWindow`: Übersetzung mit Claude neben dem Text (Zielsprache, Translate/Stop, Statuszeile, Ergebnis in einem `CodeWindow`); scrollt zeilenweise mit dem Text des Hauptfensters. |
| ClaudeApi.h / .cpp | Namespace `ClaudeApi`: API-Key in der Windows-Anmeldeinformationsverwaltung (`CredReadW`/`CredWriteW`), Einstellungsdialog, gestreamter Request an die Messages API per WinHTTP in einem eigenen Thread, Ergebnis stückweise per `PostMessage`. |
| XPathCompletion.h / .cpp | Namespace `XPathCompletion`: Vorschläge im XPath-Filter (Ctrl+Space). `Names::Scan` sammelt Element-, Attribut- und JSON-Schlüsselnamen des Textes, `Complete` liest den Ausdruck vor der Schreibmarke und liefert, was dort passt. Ohne Windows und Saxon. |
| XPathEngine.h / .cpp | Namespace `XPathEngine`: XPath 3.1 mit SaxonC-HE in einem Worker-Thread; pro Fenster nur die neueste Abfrage, Ergebnis per `PostMessage`. SaxonC ist optional und per `/DELAYLOAD` gelinkt. |
| ThirdParty/ | Scintilla und Lexilla (Quellcode, Lizenzen) mit den Projekten `Scintilla.vcxproj` und `Lexilla.vcxproj` für statische Bibliotheken. |
| Formatter.h / .cpp | Einrücken von JSON und XML, RFC-4180-Parser für CSV. |
| SyntaxHighlighter.h / .cpp | Spracherkennung (Inhalt, Dateiendung) und Tokenizer für das Syntax-Highlighting. |
| Clipboard.h / .cpp | Lesen und Schreiben der Zwischenablage, Formatliste und blockierender Prozess fürs Log. |
| ClipboardImage.h / .cpp | Klasse `ClipboardImage`: liest Bilder aus der Zwischenablage oder per WIC aus Dateien und zeichnet sie skaliert. |
| ContentView.h / .cpp | `ContentBlock` und `ContentView`: Layout, Zeichnen, Hit-Testing und Selektion von Text, Überschriften, Monospace, Eigenschaftstabellen und Bildern. |
| FileInspector.h / .cpp | `GetClipboardFiles` und `InspectFiles`: untersuchen kopierte Dateien und erzeugen die anzuzeigenden Blöcke. |
| ClipWatch.h | Zentrale Includes für die Anwendung. |
| framework.h / pch.h | Precompiled-Header und Windows-Includes. |
| Resource.h / ClipWatch.rc | Ressourcen (Icons, Menü, Dialoge, Versionsinformationen). |

## Einstiegspunkt

Die Anwendung startet in `wWinMain`, welches die Fensterklassen registriert,
das erste Hauptfenster mit der gespeicherten Geometrie erzeugt und die
Windows-Nachrichtenschleife ausführt. Tastenkürzel werden an das
Top-Level-Fenster der Nachricht übersetzt, damit sie auch bei fokussierter
Toolbar wirken.

### Wichtige Namespaces, Klassen und Funktionen
In `Json` ist der ganze JSON - Parser enthalten. Im Namespace `Log` befindet sich
die Logging-Infrastruktur, `WindowState` kapselt die persistierte Fenstergeometrie.

```plantuml
@startuml ClipWatch-Classes
!theme spacelab
title ClipWatch – Klassenübersicht

hide empty members

class "ClipWatch.cpp" as Main <<file>> {
  +wWinMain(hInstance, hPrevInstance, lpCmdLine, nCmdShow) : int
  +About(hDlg, message, wParam, lParam) : INT_PTR
}

class MainWindow {
  +{static} Create(state, showCommand) : HWND
  +{static} CreateNear(source) : HWND
  +{static} CloseAll()
  +{static} AnyWindowShown() : bool
  +{static} HideAll()
  +{static} ShowAll()
  -SetMonitoring(on)
  -CopySelection()
  -RefreshFromClipboard(resetScroll)
  -StartFileInspection(files)
}

class TrayIcon {
  +{static} Create(instance) : bool
  +{static} Destroy()
  +{static} ToggleWindows()
}

class ContentWindow {
  +Replace(first, blocks, resetScroll)
  +SelectAll()
  +SelectedText() : wstring
  +SelectedImage() : ClipboardImage
  +SetFormatting(on)
  +SetWordWrap(on)
  +SetCodeHosting(on)
  +PreferredHeight(width) : int
}

class CodeWindow {
  +SetContent(text, language, runs)
  +SetWordWrap(on)
  +SetMiniMap(on)
  +SetMiniMapWidth(width)$
  +SetSymbols(options)
  +ShowFind()
  +HideFind()
  +FindVisible() : bool
  +ApplyTouchMode()$
  +FindNext(forward)
  +SetFoldedLevels(levels)
  +FoldableLevels() : unsigned
  +SelectedText() : wstring
}

class MiniMap {
  +Create(parent, id, editor)
  +SetGrip(width)
  +Reset()
  +Update()
}

class "CodeStyles.cpp" as Styles <<file>> {
  +ConfigureEditor(sci, pointSize)
  +ApplySymbols(sci, options)
  +ApplyLanguage(sci, language, pointSize)
  +StyleFromRuns(sci, text, runs)
}

class "DfmLexer.cpp" as Dfm <<file>> {
  +lmDfm : LexerModule
  -ColouriseDfm(...)
  -FoldDfm(...)
}

package ThirdParty {
  class Scintilla <<static lib>>
  class Lexilla <<static lib>>
}

class "SyntaxHighlighter.cpp" as Syntax <<file>> {
  +DetectLanguage(text) : Language
  +LanguageFromExtension(path) : Language
  +Highlight(text, language) : vector<SyntaxRun>
}

class "Formatter.cpp" as Fmt <<file>> {
  +FormatJson(text) : optional<wstring>
  +FormatXml(text) : optional<wstring>
  +ParseCsv(text, delimiter, maxRows, total) : CsvTable
}

class "Clipboard.cpp" as Clip <<file>> {
  +GetClipboardTextContent() : wstring
  +SetClipboardContent(hWnd, text, image) : bool
  +ListClipboardFormats() : wstring
  +DescribeClipboardBlocker() : wstring
}

class ClipboardImage {
  +FromClipboard(background, source) : ClipboardImage
  +FromFile(path, background, info) : ClipboardImage
  +Empty() : bool
  +Size() : SIZE
  +FitToWidth(maxWidth) : SIZE
  +Crop(area) : ClipboardImage
  +CreatePackedDib() : HGLOBAL
  +Draw(hdc, dest)
}

class ContentView {
  +UpdateFonts()
  +Replace(first, blocks)
  +Layout(hdc, width)
  +Paint(hdc, origin, clip, active)
  +HitTest(hdc, point) : Hit
  +SetWordWrap(on)
  +ContentWidth() : int
  +SetCodeHosting(on)
  +HostedText() : wstring
  +SetTextSelection(anchor, caret)
  +SetImageSelection(block, from, to)
  +SelectedText() : wstring
  +SelectedImage() : ClipboardImage
}

struct ContentBlock {
  +style : Style
  +text : wstring
  +properties : vector<Property>
  +image : ClipboardImage
}

class "FileInspector.cpp" as Inspector <<file>> {
  +GetClipboardFiles() : ClipboardFiles
  +InspectFiles(files, background, stop) : vector<ContentBlock>
}

ContentView o-- ContentBlock
ContentBlock *-- ClipboardImage
Inspector ..> ContentBlock : erzeugt
Inspector ..> ClipboardImage : FromFile()

struct WindowState {
  +x : int
  +y : int
  +width : int
  +height : int
  +maximized : bool
  +HasGeometry() : bool
}

struct ViewSettings {
  +formatting : bool
  +wordWrap : bool
  +miniMap : bool
  +miniMapWidth : int
  +symbols : SymbolOptions
  +toolbarLabels : bool
  +foldedLevels : unsigned
  +zoom : int
}

namespace Json {
  enum Type {
    Null
    Boolean
    Number
    String
    Array
    Object
  }

  class Value {
    +GetType() : Type
    +IsObject() : bool
    +AsString() : const string*
    +Find(key) : const Value*
    +Set(key, value) : Value&
    +Serialize(pretty) : string
  }

  struct ParseResult {
    +value : Value
    +ok : bool
    +offset : size_t
    +message : string
  }

  ParseResult *-- Value
}

namespace Log {
  enum Level {
    Trace
    Debug
    Info
    Warning
    Error
  }

  class Text {
    +Value() : const wstring&
  }

  class Entry {
    +Entry(Level, file, line, function)
    +operator()(Text)
  }

  class ScopeTimer {
    +ScopeTimer(Level, file, line, func, msg)
  }

  Entry --> Text
  ScopeTimer --> Text
}

Main ..> MainWindow : Create()
Main ..> TrayIcon : Create() / Destroy()
TrayIcon ..> MainWindow : ShowAll() / HideAll()
MainWindow *-- ContentWindow
MainWindow *-- CodeWindow
ContentWindow *-- ContentView
MainWindow ..> ContentWindow : HostedText() → CodeWindow
CodeWindow ..> Styles
CodeWindow --> ThirdParty.Scintilla : Editor
CodeWindow *-- MiniMap
MiniMap ..> ThirdParty.Scintilla : liest Text und Stile
Styles ..> ThirdParty.Lexilla : LexerModule::Create()
Styles ..> Dfm : lmDfm
Dfm ..> ThirdParty.Lexilla : lexlib
Styles ..> Syntax : TokenColour() / KeywordList()
ContentView ..> Syntax : Highlight()
ContentView ..> Fmt : FormatJson() / ParseCsv()
MainWindow ..> Clip : lesen / schreiben
MainWindow ..> Inspector : Worker-Thread
Main ..> WindowState : lädt
Main ..> ViewSettings : LoadViewSettings()
MainWindow ..> ViewSettings : SaveViewSettings()
MainWindow ..> WindowState : speichert / versetzt
Main ..> Log.Entry : LOG_MESSAGE(...)
WindowState ..> Json.ParseResult : ParseFile()
WindowState ..> Json.Value : GetInt/GetBoolean/Set

@enduml
```

### Persistierte Einstellungen (`window.json`)
Unter `%LOCALAPPDATA%\ClipWatch\window.json` liegen zwei Objekte:
`window` (`WindowState`, Geometrie des zuletzt geschlossenen Fensters) und
`view` (`ViewSettings`, die Schalter *Format*, *Wrap*, *Minimap*,
*Status bar* als `statusBar`, die Tabulatorbreite als `tabWidth`,
*Show symbol* als `showSpaceTab`, `showEndOfLine`, `showNonPrinting`,
`showControlChars`, `showIndentGuide`, `showWrapSymbol`,
*Toolbar labels*, die zugeklappten Ebenen als Liste, der Zoom in Punkten und
*Allow only one instance* als `singleInstance`, *Start in tray* als
`startInTray`, der globale Hotkey als Text `hotkey` wie „Win+Shift+V“ und
`hotkeyEnabled`, der Balloon als `trayNotifications`, *Close to tray* als `closeToTray`, *Minimize to tray* als
`minimizeToTray`). Dazu kommt `xpath` (`XPathSettings`: die letzten
Ausdrücke des XPath-Filters als `history`, die Eingabeart `input`,
*Any ns* als `anyNamespace`, der Rand des `DockPane` als `dock`
(`left`, `top`, `right`, `bottom`), seine Breite oder Höhe bei 96 DPI als
`dockSize` (0: zwei Fünftel), `floating` und `window`, die Geometrie des
schwebenden Fensters wie oben; ohne sie öffnet es rechts neben seinem
Hauptfenster) und `explorer` (`ExplorerSettings`: die Wurzeln als `roots`,
`matchCase`, `open` und der Platz wie beim Filter, zuerst links) und
`translation` (`TranslationSettings`: die Zielsprache als `language`, das
Modell als `model` und der Platz wie beim Filter, zuerst rechts). Der
API-Key steht nicht in der Datei, sondern in der
Anmeldeinformationsverwaltung. Die
ausgeschalteten Ränder stehen in `view.hiddenDocks`, z.B. `["bottom"]`. Die Schalter
werden beim Umschalten sofort gespeichert und gelten für neue Fenster und den
nächsten Start; bereits offene Fenster behalten ihren Zustand. Beim Schreiben
bleibt das jeweils andere Objekt erhalten.

```plantuml
@startjson
!theme spacelab
{
  "view": {
    "formatting": true,
    "wordWrap": true,
    "miniMap": true,
    "miniMapWidth": 60,
    "showSpaceTab": false,
    "showEndOfLine": false,
    "showNonPrinting": false,
    "showControlChars": true,
    "showIndentGuide": false,
    "showWrapSymbol": true,
    "toolbarLabels": true,
    "foldedLevels": [2],
    "zoom": 2,
    "singleInstance": false,
    "startInTray": false,
    "hotkey": "Win+Shift+V",
    "hotkeyEnabled": true,
    "trayNotifications": true,
    "closeToTray": false,
    "minimizeToTray": false
  },
  "window": {
    "x": 100,
    "y": 100,
    "width": 800,
    "height": 600,
    "maximized": false
  }
}
@endjson
```

## Explorer

*View → Explorer* (Ctrl+Shift+E) öffnet ein `ExplorerWindow`, zuerst links
angedockt. Oben stehen Dateinamenfilter, Suche und der Schalter *Aa*,
darunter eine Statuszeile und der Baum (`WC_TREEVIEW` mit den kleinen
Systemicons). Die Wurzeln sind die zuletzt kopierten Ordner und Archive:
`MainWindow::UpdateExplorerRoots` reicht die Dateien der Zwischenablage an
`ShowClipboardFiles` weiter, auch bei pausierter Überwachung, aber nicht,
wenn die Zwischenablage einem eigenen Fenster gehört. Beim Öffnen ruft
`MainWindow::OpenExplorer` `OpenAtClipboardFiles` auf: Liegen nur Dateien in
der Zwischenablage, öffnet `SelectPath` die Ordner bis zur ersten und markiert
sie; liegt sie unter keiner Wurzel, wird ihr Ordner zur Wurzel, sofern die
Wurzeln in dieser Sitzung nicht von Hand gewählt wurden (`s_rootsChosen`).
Ordner werden beim
Aufklappen gelesen, Archive über `Zip::ReadDirectory` und `Zip::BuildTree`
(einmal gelesen, zwischengespeichert).

`ExplorerScan::NamePattern` macht aus Jokerzeichen (`*.cpp; *.h`) und
`TextPattern` aus Text (ggf. mit `\b` für ganze Wörter) ECMAScript-Muster;
mit dem Schalter *.\** wird die Eingabe direkt verwendet. Filter und Suche laufen in `ExplorerScan::Run` in einem Worker-Thread, der
Pakete von Treffern mit `PostMessage` schickt; eine Generationsnummer
verwirft Pakete einer überholten Suche. Der Baum wird dann aus den Treffern
aufgebaut; gefundene Zeilen stehen als eigene Einträge unter ihrer Datei,
per Custom Draw mit grauer Zeilennummer und hervorgehobenem Treffer. Mit
dem Schalter ☰ stehen die Treffer flach unter ihrer Wurzel, der Ordner grau
hinter dem Namen (`Node::detail`).

Die Auswahl (Ctrl/Shift für mehrere) geht nach kurzer Pause als
`ExplorerSelection` per `WM_EXPLORER_OPEN` ans Hauptfenster.
`ShowExplorerSelection` pausiert, leert den Textteil und startet die
Dateiprüfung wie bei kopierten Dateien; Einträge von Archiven entpackt der
Worker vorher mit `Zip::ExtractToTemp`, die Überschrift nennt den Pfad im
Archiv. Eine Zeile der Suche wählt nach dem Ergebnis mit
`CodeWindow::Reveal` den Treffer aus: an Zeile und Spalte, und wenn der
Text neu eingerückt wurde, als n-tes Vorkommen. Ctrl+C (`WM_EXPLORER_COPY`)
legt die Auswahl als `CF_HDROP` in die Zwischenablage, Einträge von
Archiven vorher entpackt. Die temporären Ordner räumt erst der nächste
Start weg (`Zip::RemoveTempFiles`), damit eingefügte Dateien noch da sind.

## XPath-Filter

*Edit → XPath filter* (Ctrl+Shift+Q) öffnet ein `FilterWindow` in einem
`DockPane`. Das Hauptfenster gibt ihm in `UpdateCodePane` den gezeigten
Text (`UpdateFilterSource`); ist er neu, wird der Ausdruck neu ausgewertet.

### Docksystem

Der `DockPane` ist ein Child-Fenster mit Kopfzeile (Titel, Knöpfe links,
unten, rechts, schweben, schließen) und Splitter, das eine oder mehrere
Seiten hält, das `FilterWindow` und das `ExplorerWindow`. Ab zwei Seiten
zeigt er unten Reiter wie Visual Studio: Klick wählt, Mittelklick schließt,
Herausziehen lässt die Seite schweben. Die Knöpfe gelten der aktiven Seite,
Ziehen und Doppelklick der Kopfzeile dem ganzen Pane.

Welche Seite in welchen Pane kommt, entscheidet der `DockManager` des
Hauptfensters: höchstens ein angedockter Pane pro Rand; wird ein Werkzeug
an einen besetzten Rand gedockt, wird es dort ein Reiter, und ein
schwebender Pane, der auf einem besetzten Rand losgelassen wird, gibt dort
alle Seiten ab. Die letzte Seite nimmt ihren Pane mit. `ShowSide` blendet
einen Rand mit allen Seiten aus, ohne sie zu schließen (*View → Docks*,
Ctrl+B, Ctrl+J, Ctrl+Alt+B, die Knöpfe am Ende der Toolbar). Das
Hauptfenster kennt seine Werkzeuge nur über Nummern (`kToolFilter`,
`kToolExplorer`) und bekommt `WM_DOCK_PANE` mit `DockNotify::Layout`,
`Changed` (neu anordnen und speichern) und `Closing` (Platz merken).

Ein Pane kennt zwei Zustände:

- **Angedockt** ist er Child des Hauptfensters. `MainWindow::LayoutChildren`
  zieht zuerst die Toolbar ab, gibt den Rest (`DockArea`) an
  `DockManager::Layout`, das links und rechts über die ganze Höhe, dann oben
  und unten dazwischen jedem Pane mit `DockPane::Place` seinen Streifen gibt
  und den Rest zurückgibt; darin liegen Inhalt, Code-Ansicht und Webseite wie bisher.
  Der Splitter liegt im Pane selbst, an der Innenkante: Ziehen ändert die
  Größe (bei 96 DPI gespeichert) und meldet `DockNotify::Layout`, das
  Loslassen `DockNotify::Changed`.
- **Schwebend** wird der Pane per `SetParent` in ein eigenes Top-Level-Fenster
  (`CLIPWATCH_DOCK_FRAME`) umgehängt, das dem Hauptfenster gehört (Owner):
  es bleibt davor, wird mit ihm minimiert und geschlossen, `HideAll`/`ShowAll`
  nehmen es mit. Beim Andocken kommt der Pane zurück und das Fenster wird
  zerstört. Weil der Pane und sein Inhalt dabei den Monitor wechseln
  können, bekommen beide `WM_DPICHANGED_AFTERPARENT`.

Ziehen der Kopfzeile reißt den angedockten Pane heraus: er wird schwebend,
das Fenster unter die Maus gelegt und mit `WM_SYSCOMMAND`/`SC_MOVE |
HTCAPTION` in die Verschiebeschleife des Systems geschickt. Dort zeigt
`WM_MOVING` mit einem halbdurchsichtigen Layered-Fenster, wo der Pane
andockt, wenn die Maus in einem Drittel nahe einem Rand von `DockArea`
losgelassen wird; `WM_EXITSIZEMOVE` dockt dann per `PostMessage` an.

```plantuml
@startuml Docksystem
!theme spacelab
participant MainWindow as M
participant DockPane as P
participant "Schwebendes\nFenster" as F
participant FilterWindow as W
participant DockManager as D
M -> D : Open(id, caption, DockState, create)
D -> P : Create, AddPage(W), Show()
P -> M : WM_DOCK_AREA (Bereich unter der Toolbar)
P -> D : DockPage / FloatPage / TearOffPage / ClosePage
D -> M : WM_DOCK_PANE(Layout / Changed / Closing, id)
M -> D : Layout(area) in LayoutChildren
D -> P : Place(area)
P -> F : Float(): SetParent(P, F)
F -> M : WM_COMMAND (Tastenkürzel)
M -> W : HandleCommand(id), wenn der Fokus im Filter ist
@enduml
```

Tastenkürzel übersetzt die Nachrichtenschleife für das Top-Level-Fenster:
angedockt das Hauptfenster, schwebend das Fenster des Pane, das sie an das
Hauptfenster weitergibt. `MainWindow` reicht Menübefehle und Kürzel
(`lParam == 0`) an `FilterWindow::HandleCommand` bzw.
`ExplorerWindow::HandleCommand`, solange der Fokus im Werkzeug ist
(`RouteToTool`); Toolbar-Knöpfe gelten immer dem Hauptfenster. Ctrl+Shift+Q
öffnet, fokussiert oder schließt (`ToggleFilter`), der Toolbar-Knopf
öffnet und schließt. Wie angedockt wird, speichert `FilterWindow::SaveDock`
bei jeder Änderung in `XPathSettings::dock`.

*Edit → XPath of element to filter* (Ctrl+Shift+X, `IDM_XPATH_OF_ELEMENT`)
holt mit `CodeWindow::XPathAtSelection` den Pfad zum Element am Cursor und
setzt ihn mit `FilterWindow::SetExpression` ein. Bei XML liefert `ScanMarkup`
(derselbe Scan wie für *Select element content*) die umgebenden Elemente mit
Namen und Position unter gleichnamigen Geschwistern: `/a/b[2]/c`, auf einem
Attribut im Start-Tag `/@name`. Bei JSON zählt ein toleranter Scan (Strings,
Klammern, Kommas) Schlüssel und Array-Positionen bis zum Cursor und baut
Lookups wie `?a?b?2?c`; Schlüssel, die kein NCName sind, als `?("…")`.
Steht die Eingabe des Filters weder auf *Auto* noch auf der passenden Art,
wird sie umgestellt.

```plantuml
@startuml XPath-Filter
!theme spacelab
participant "FilterWindow\n(UI-Thread)" as F
participant "XPathEngine\nWorker-Thread" as W
participant "SaxonC-HE" as S
F -> W : Submit(hwnd, id, Query)
note right of W : pro Fenster nur\ndie neueste Abfrage
W -> S : parseXml/parseJson (gecacht)
W -> S : evaluate(Ausdruck)
W -> S : evaluate(Serialisierer, $r)
W --> F : PostMessage(WM_APP_XPATH_RESULT, id, XPathResult*)
@enduml
```

- Getippt wird mit 350 ms Verzögerung ausgewertet, Enter sofort. Ergebnisse
  tragen die `id` der Abfrage; ältere werden verworfen.
- Saxon-Objekte gehören dem Thread, der den `SaxonProcessor` erzeugt hat;
  darum läuft alles in einem einzigen Worker. Werte sind referenzgezählt;
  `Ref<T>` hält eine Referenz und löscht beim letzten Loslassen, auch die
  Items, die `itemAt` und `getHead` an den Aufrufer abgeben.
- Das geparste Dokument bleibt, solange derselbe Text kommt. Für XML werden
  die Präfixe des Wurzelelements deklariert; *Any ns* setzt
  `UnprefixedElementMatchingPolicy::ANY_NAMESPACE`.
- Die Ausgabe erzeugt ein zweiter XPath-Ausdruck (`kSerializer`) mit
  `serialize()`: Knoten als XML, Maps und Arrays als JSON, Attribute als
  `name="value"`, höchstens 10 000 Items.
- **Vorschläge (Ctrl+Space):** `XPathCompletion` braucht kein Saxon. Der
  Text wird einmal flach nach Namen durchsucht (XML: Element → Kinder,
  Attribute, Eltern; JSON: Schlüssel → Schlüssel der Objekte darunter,
  Array-Inhalte unter `key` + `\x1F[]`) und neu, wenn Text oder Eingabeart
  wechseln. Der Ausdruck bis zur Schreibmarke wird in Tokens zerlegt und
  von hinten gelesen: nach `/`, `//`, `@`, `::` wird der Pfad davor über
  die Namen verfolgt (Prädikate übersprungen, unbekannte Schritte ergeben
  alle Namen), nach `?` die Lookup-Kette, nach einem vollständigen Operanden
  kommen Operatoren, sonst Namen des Kontexts (im Prädikat dessen Element),
  Funktionen und `for`/`let`/`if`. In Strings und Kommentaren nichts.
  Die Liste ist ein eigenes Popup (`WS_EX_NOACTIVATE`) mit einer
  owner-drawn `LBS_NODATA`-Listbox; der Fokus bleibt im Eingabefeld, dessen
  Subclass Pfeile, Bild auf/ab, Enter, Tab und Escape umleitet.
- Ohne SDK (`CLIPWATCH_SAXON` fehlt) bleibt nur die Oberfläche mit einem
  Hinweis. Fehlt `saxonc-core-he.dll` zur Laufzeit, meldet das Ergebnis
  `unavailable`; beim nächsten Versuch wird erneut gesucht.

## Updates

`Updater` erkennt ein neueres Release oder einen neueren Build und ersetzt
auf Wunsch den laufenden. Der Weg über GitHub-Releases ist aus WinAlign und
LogViewer übernommen.

- **GitHub:** Ist die Quelle leer oder `github`, fragt `CheckGitHub`
  `https://api.github.com/repos/kokolorix/ClipWatch/releases/latest` (mit
  User-Agent `ClipWatch/<Version>`, ohne Anmeldung: 60 Anfragen pro Stunde,
  daher alle sechs Stunden). `GitHubRelease::ParseLatestRelease` nimmt die
  Version aus dem Tag (`Version1.0.0.240`) und das Asset
  `….<Plattform>.zip` mit Größe und `digest` (SHA-256). Neuer heißt hier:
  `GitHubRelease::CompareVersions` gegen `VER_VERSION_STR`, nicht die
  Link-Zeit. `InstallFromGitHub` lädt das ZIP, prüft Größe und SHA-256,
  schreibt es nach `%TEMP%\ClipWatch-update-<pid>.zip` und liest es mit
  `Zip::ReadDirectory`/`Zip::Read` (ZipArchive.h). Aus dem Ordner
  `<Plattform>/` (oder der Wurzel) kommen der Marker und nur Dateien ohne
  Pfad; die EXE muss zum Marker passen (Größe, SHA-256, Link-Zeit) und zur
  eigenen Maschine (`IMAGE_FILE_HEADER::Machine`). Alle Dateien werden erst
  als `<Name>.new` geschrieben, dann per `SwapIn` über `<Name>.old`
  getauscht; die EXE entscheidet, eine gesperrte PDB wird nur geloggt.
  `HandleStartup` löscht danach auch `ClipWatch.pdb.old` und
  `ClipWatch.version.json.old`. Gepackt werden die ZIPs von
  `Tools/PublishRelease.ps1` (Hilfsprojekt `release/Release.vcxproj`), das
  auch Tag und Release über die GitHub CLI anlegt.
- **Automatisch:** `ViewSettings::checkForUpdates` (`view.checkForUpdates`)
  schaltet die regelmäßigen Prüfungen; `Updater::SetAutomatic` setzt den
  Laufzustand, `MainWindow::SetCheckForUpdates` speichert ihn
  (Menü *Help → Check for updates automatically*, Einstellungsseite,
  Häkchen im Dialog).

- **Versionsmarker:** Der Post-Build-Schritt eines Release-Builds ruft
  `Tools/WriteBuildInfo.ps1` auf. Das Skript schreibt
  `ClipWatch.version.json` neben die EXE: `version`, `branch`, `commit`,
  `dirty` aus `Version.h`, `linkTime` (TimeDateStamp des PE-Headers),
  `built`, `file`, `size` und `sha256`. Danach verteilt `Tools/Deploy.ps1`
  nach `P:\Sachen\SW\Tools\ClipWatch\$(Platform)`. Es beendet ein
  ClipWatch, dessen `Process.Path` die EXE dort ist (zuerst `taskkill /PID`
  ohne `/F`, nach 5 s `Kill`), kopiert EXE, `$(TargetName).pdb`
  (`-PdbName`) und Log-Skripte mit Wiederholungen und den Marker zuletzt.
  Die Release-Konfigurationen erzeugen die PDB ausdrücklich (`/Zi`,
  `/DEBUG`, `ProgramDatabaseFile`) und setzen `/OPT:REF` und `/OPT:ICF`,
  die `/DEBUG` sonst abschaltet. Fehlt die PDB, meldet das Skript
  `warning DEPLOY002` und löscht eine alte PDB im Deploy-Ordner, die nicht
  mehr zur EXE passt. Jede Datei, die sich nicht schreiben lässt, ergibt eine
  MSBuild-Meldung `error DEPLOY001` und lässt den Build fehlschlagen
  (`if errorlevel 1 exit /b 1`). Die Link-Zeit unterscheidet auch Builds desselben Commits und
  Dirty-Builds; die laufende Instanz liest sie aus ihrem eigenen Image
  (`GetModuleHandle(nullptr)`), nicht aus der Datei, die pCloud schon ersetzt
  haben kann.
- **Quelle:** pro Maschine in der Anmeldeinformationsverwaltung
  (`Credentials`, `ClipWatch/Update source`). Leer heißt: GitHub (früher:
  der Ordner der laufenden EXE, der jetzt ausdrücklich eingetragen wird). Ein Ordner wird zuerst selbst, dann im Unterordner der
  eigenen Plattform (`x64`, `ARM64`, `Win32`) durchsucht; ohne Marker
  liefern PE-Header und Versionsressource der dortigen EXE die Daten. Ein
  pCloud-Freigabelink wird über die öffentliche API aufgelöst
  (`showpublink?code=…` für den Ordnerinhalt, `getpublinkdownload` für
  Server und Pfad einer Datei); `e.pcloud.link` fragt zuerst
  `eapi.pcloud.com`, sonst zuerst `api.pcloud.com`, bei einem Fehler die
  andere Region. Eine andere https-URL zeigt auf den Marker, die EXE liegt
  daneben.
- **Ablauf:** Ein Message-only-Fenster plant die Prüfungen (20 s nach dem
  Start, dann 6 h für GitHub, 10 min für Ordner, 60 min für Links). Jede Prüfung läuft in
  einem eigenen Thread und meldet ihr Ergebnis per `PostMessage`. Ist
  `linkTime` größer als die eigene (bei GitHub: die Version), meldet
  `TrayIcon::ShowUpdateBalloon` den Build einmal; ein Klick öffnet den Dialog. Help- und Tray-Menü zeigen
  dann *Update to …*.
- **Austausch:** Ist die Quell-EXE die laufende Datei, wird nur neu
  gestartet. Sonst landet die neue EXE als `ClipWatch.exe.new` neben der
  laufenden, wird gegen Größe, SHA-256 und Link-Zeit geprüft, die laufende
  wird zu `ClipWatch.exe.old` umbenannt (bei einem laufenden Image erlaubt)
  und die neue nimmt ihren Namen ein.
- **Neustart:** `ClipWatch.exe --updated <pid> <linkTime>`, danach
  `MainWindow::CloseAll`. `Updater::HandleStartup` läuft in `wWinMain` vor
  `SingleInstance::Register`, wartet auf das Ende des alten Prozesses (der
  noch `window.json` schreibt und den Mutex hält) und löscht
  `ClipWatch.exe.old`. Ist die Datei auf der Platte noch nicht der neue
  Build, weil pCloud sie erst ersetzt, wenn kein Prozess sie mehr mappt,
  startet eine Kopie in `%TEMP%` (`ClipWatch-update-<pid>.exe` mit
  `--launch "<Pfad>"`, `%TEMP%` als aktueller Ordner, damit sie nichts im
  Deploy-Ordner hält). `WaitForNewFile` pollt in einem eigenen Thread
  (`PollForBuild`) einmal pro Sekunde das Verzeichnislisting
  (`FindFirstFileExW`: Größe, Schreibzeit), das den Ordner öffnet, nicht die
  Datei; auch `GetFileAttributesExW` würde die Datei öffnen, und pCloud
  ersetzt keine offene Datei. Erst wenn sich der Eintrag geändert hat und
  zwei Sekunden stabil ist, liest sie einmal die Link-Zeit. Ist sie mindestens
  die erwartete, startet sie die EXE mit `--updated <eigene pid> <linkTime>`;
  die neue Instanz wartet auf das Ende der Kopie und löscht sie. Nach 5 s
  ohne neue Datei zeigt ein TaskDialog die Wartezeit, mit *Start the current
  file now* und *Cancel* (startet nichts). Ein Zeitlimit gibt es nicht.

## Übersetzung mit Claude

*Edit → Translate with Claude* (Ctrl+Shift+T, `IDM_TRANSLATE`, auch im
Kontextmenü des `CodeWindow`, siehe `SetTranslateCommand`) nimmt in
`MainWindow::TranslateText` die Auswahl der Code-Ansicht samt Startzeile
(`CodeWindow::SelectionStartLine`), ohne Auswahl den ganzen Text, öffnet
das `TranslationWindow` als Werkzeug `kToolTranslation` (zuerst rechts
angedockt) und startet `TranslationWindow::Translate`. Fehlt der API-Key,
kommt erst der Dialog *Claude settings* (`IDD_CLAUDE`).

```plantuml
@startuml Übersetzung
!theme spacelab
participant "MainWindow" as M
participant "TranslationWindow\n(UI-Thread)" as T
participant "ClaudeApi\nWorker-Thread" as W
participant "api.anthropic.com" as A
M -> T : Translate(Text, Startzeile, Quelltext)
T -> W : StartTranslation(hwnd, Generation, Request, stop_token)
W -> A : POST /v1/messages, "stream": true
A --> W : Server-Sent Events (content_block_delta ...)
W --> T : PostMessage(WM_CLAUDE_TRANSLATION, Generation, Event*)
T -> T : alle 120 ms SetContent + FollowSource
@enduml
```

- **Request:** Modell aus `TranslationSettings::model` (Standard
  `claude-opus-5-5`), `output_config.effort` `low`, `max_tokens` 64 000,
  gestreamt; bei Modellen, die es kennen, `fallbacks: "default"` mit der
  Beta `server-side-fallback-2026-07-01`. Der System-Prompt verlangt nur
  zuerst eine Zeile `@@source: <Sprache>@@` mit der erkannten Ausgangssprache
  (englisch), die `TakeText` abtrennt und als
  `ClaudeTranslationEvent::Source` meldet, danach nur die Übersetzung mit
  **derselben Zeilenstruktur**; der Text steht zwischen
  `<text>`-Tags und gilt als Daten, nicht als Anweisung.
- **Streaming:** `WinHttpReadData` liefert Stücke; Events enden mit einer
  Leerzeile, ihre `data:`-Zeilen sind JSON (`Json::Parse`). `text_delta`
  wird als `ClaudeTranslationEvent::Text` gepostet, `message_stop` beendet
  sauber, `stop_reason` `max_tokens` oder `refusal` und `error`-Events
  werden gemeldet, ebenso HTTP-Fehler mit `error.message`. Ein neuer
  Request oder *Stop* erhöht die Generation; ein `std::stop_callback`
  schließt das Request-Handle, damit ein wartendes Lesen sofort endet.
- **Synchrones Scrollen:** `CodeWindow` meldet vertikales Scrollen mit
  `WM_CODE_SCROLLED`; `TopLine` liefert die Dokumentzeile oben plus den
  Anteil umbrochener Zeilen, `ScrollTopTo` stellt sie ein. Das Hauptfenster
  reicht seine Position an `TranslationWindow::FollowSource`, die
  Übersetzung meldet eigenes Scrollen mit `WM_TRANSLATION_SCROLLED`, und
  das Hauptfenster holt `SourceTopLine`. Jede Seite merkt sich die
  Position, die sie selbst gesetzt hat (`m_setTop`, `m_syncedTop`), und
  ignoriert deren Meldung, damit kein Pingpong entsteht. Zeile *n* der
  Übersetzung entspricht Startzeile + *n*; weichen die Zeilenzahlen nach
  dem Ende um mehr als eine ab, wird anteilig umgerechnet.
  Ob das Hauptfenster noch denselben Text zeigt, sagt
  `CodeWindow::ContentVersion` (zählt bei jedem neuen Text und jeder
  Bearbeitung hoch, nicht aber, wenn derselbe Text nur eine andere Sprache
  oder Einfärbung bekommt); `SetMainVersion` wird vor jedem Abgleich aufgerufen.
  Die Übersetzung übernimmt *Word wrap* des Hauptfensters.
- **Synchrone Auswahl:** `CodeWindow` meldet jede Bewegung von Auswahl
  oder Schreibmarke mit `WM_CODE_SELECTION_MOVED`, außer an die Stelle, an
  die `SelectLines` oder `SetContent` sie gesetzt hat
  (`SelectionPlaced`). Ein Klick oder eine Taste in der Ansicht hebt das
  auf, die Auswahl des Benutzers zählt also immer. `SelectedLines` liefert
  die Zeilen, `SelectLines` markiert ganze Zeilen per `SCI_SETSELECTION`
  (ohne zu scrollen). Hauptfenster → `FollowSourceSelection`, Übersetzung →
  `WM_TRANSLATION_SELECTED` und `SourceSelection`. Scintilla meldet die
  Auswahl erst beim Zeichnen; ein gemerkter Vergleichswert auf jeder Seite
  veraltete dabei und schluckte später Klicks, deshalb entscheidet das nun
  `CodeWindow` selbst. Eine so gesetzte Auswahl im Hauptfenster zählt für
  *Translate* nicht als Auswahl.
- **Automatisch neu übersetzen:** `RefreshFromClipboard` ruft
  `QueueAutoTranslation`: bei aktiver Überwachung, offener Übersetzung und
  einem Text, dessen `ContentVersion` nicht die übersetzte ist, wird
  `m_translationPending` gesetzt. `TryAutoTranslation` übersetzt nur, wenn
  das Fenster (oder ein schwebender Bereich davon) im Vordergrund steht;
  sonst holt `WM_ACTIVATE` das per `IDM_TRANSLATE_PENDING` nach. Ohne
  API-Key passiert nichts. Für ein Bild ohne Text (`AutoTranslationDue`)
  zählt `GetClipboardSequenceNumber` beim Lesen (`m_imageSequence`), da
  dasselbe Bild beim erneuten Lesen (Themewechsel) kein neues ist.
- **Bilder:** `TranslateText` nimmt ohne Text oder bei markiertem
  Bildausschnitt das Bild, verkleinert es mit `ClipboardImage::ScaledToFit`
  (2576, sonst 1568, 1024 Pixel), bis das PNG unter 3,7 MB liegt (Base64:
  unter 5 MB, die Grenze der API), und ruft
  `TranslationWindow::TranslateImage`. `ClaudeTranslationRequest::image`
  geht als `image`-Block (Base64, `image/png`) vor dem Auftrag; der
  System-Prompt verlangt dann eine Zeile pro Bildzeile und
  `@@source: none@@` für ein Bild ohne Text.
- **Zielsprache:** Combo-Box mit gängigen Sprachen, frei editierbar.
  Auswahl oder Enter speichert sie in `TranslationSettings::language` und
  übersetzt denselben Text neu; Verlassen des Feldes speichert nur.

## Build

Das Projekt wird mit Visual Studio über `ClipWatch.slnx` gebaut; die
Projektverweise bauen zuerst `ThirdParty/Scintilla.vcxproj` und
`ThirdParty/Lexilla.vcxproj` (statische Bibliotheken für Win32, x64 und
ARM64) und linken sie in die EXE.

SaxonC-HE für den XPath-Filter ist optional (nur x64, nicht im Repository):
liegt das SDK in `ThirdParty/saxonc/`, setzt `ClipWatch.vcxproj`
`CLIPWATCH_SAXON=1`, kompiliert SaxonCs C++-API aus den Quellen des SDK mit,
linkt `saxonc-core-he.lib` verzögert (`/DELAYLOAD`) und kopiert
`saxonc-core-he.dll` neben die EXE; siehe `ThirdParty/README.md`.

Die Dokumentation erzeugt Doxygen als Custom-Build-Schritt aus
`ClipWatch.dox`. Diagramme stehen als ```` ```plantuml ````-Blöcke direkt in
Markdown; Doxygen rendert sie seit 1.9.8 selbst als Bild (der VS-Code-Preview
ebenfalls). Voraussetzungen:

- `PLANTUML_JAR_PATH` zeigt auf `Tools/plantuml-java8-SNAPSHOT.jar`
  (relativ zum Projektverzeichnis, aus dem der Custom Build Doxygen startet).
  Ist der Pfad falsch, meldet Doxygen einen Fehler, schaltet PlantUML ab und
  zeigt die Blöcke als Quelltext.
- `java` ist im `PATH` oder `JAVA_HOME` ist gesetzt.
- Nach `@startuml` darf ein Name stehen (`@startuml ClipWatch-Classes`), er
  wird zum Dateinamen des Bildes. Andere Diagrammarten wie `@startjson`
  funktionieren im selben Block.

## Repository

Der Quellcode befindet sich unter
[github.com/kokolorix/ClipWatch](https://github.com/kokolorix/ClipWatch).
