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
    Versionsressource, alle sichtbaren Shell-Eigenschaften und ein Hexdump
    der ersten 256 Bytes.
  - **Ordner**: Anzahl Dateien und Unterordner, Größe der enthaltenen Dateien.
- Zeigt alles untereinander im Client-Bereich des Hauptfensters an; Bilder
  werden auf die Fensterbreite verkleinert, nie vergrößert.

## Fenster, Toolbar und Selektion

- Beliebig viele Fenster; die Anwendung endet mit dem letzten. Das zuletzt
  geschlossene Fenster bestimmt die Geometrie für den nächsten Start.
- Toolbar und Menü:
  | Befehl | Kürzel | Wirkung |
  |---|---|---|
  | Monitor clipboard | Ctrl+M | Überwachung dieses Fensters an/aus; beim Einschalten wird der aktuelle Inhalt geholt. Pausierte Fenster tragen „– paused“ im Titel. |
  | New window | Ctrl+N | Öffnet ein weiteres, um eine Titelleiste versetztes Fenster. |
  | Copy | Ctrl+C, Ctrl+Ins | Kopiert die Selektion. |
  | Select all | Ctrl+A | Markiert den ganzen Text. |
  | Close window | Ctrl+W | Schließt dieses Fenster. |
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
- Die Toolbar-Symbole stammen aus *Segoe Fluent Icons* bzw. *Segoe MDL2
  Assets* und sind damit DPI-unabhängig; fehlt beides, zeigt sie nur Text.

## Aufbau

| Datei | Beschreibung |
|---|---|
| [ClipWatch.cpp](@ref ClipWatch.cpp) | Einstiegspunkt `wWinMain` mit Nachrichtenschleife und der About-Dialog. |
| MainWindow.h / .cpp | Klasse `MainWindow`: Hauptfenster mit Toolbar, Überwachung, Kopier-Ablauf, Clipboard-Retry und Datei-Worker; eine Instanz pro Fenster. |
| ContentWindow.h / .cpp | Klasse `ContentWindow`: Child-Fenster mit Scrolling, Maus-Selektion und Double-Buffering. |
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
  -SetMonitoring(on)
  -CopySelection()
  -RefreshFromClipboard(resetScroll)
  -StartFileInspection(files)
}

class ContentWindow {
  +Replace(first, blocks, resetScroll)
  +SelectAll()
  +SelectedText() : wstring
  +SelectedImage() : ClipboardImage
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
MainWindow *-- ContentWindow
ContentWindow *-- ContentView
MainWindow ..> Clip : lesen / schreiben
MainWindow ..> Inspector : Worker-Thread
Main ..> WindowState : lädt
MainWindow ..> WindowState : speichert / versetzt
Main ..> Log.Entry : LOG_MESSAGE(...)
WindowState ..> Json.ParseResult : ParseFile()
WindowState ..> Json.Value : GetInt/GetBoolean/Set

@enduml
```

### Persistiertes Fenster-Layout (`window.json`)
`WindowState` wird unter `%LOCALAPPDATA%\ClipWatch\window.json` als JSON abgelegt:

```plantuml
@startjson
!theme spacelab
{
  "x": 100,
  "y": 100,
  "width": 800,
  "height": 600,
  "maximized": false
}
@endjson
```

## Build

Das Projekt wird mit Visual Studio über `ClipWatch.vcxproj` gebaut.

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
