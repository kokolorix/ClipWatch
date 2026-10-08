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

## Aufbau

| Datei | Beschreibung |
|---|---|
| [ClipWatch.cpp](@ref ClipWatch.cpp) | Enthält den Einstiegspunkt `wWinMain`, die Fensterprozedur `WndProc` sowie die Hilfsfunktion `GetClipboardTextContent`. |
| ClipboardImage.h / .cpp | Klasse `ClipboardImage`: liest Bilder aus der Zwischenablage oder per WIC aus Dateien und zeichnet sie skaliert. |
| ContentView.h / .cpp | `ContentBlock` und `ContentView`: Layout und Zeichnen von Text, Überschriften, Monospace, Eigenschaftstabellen und Bildern. |
| FileInspector.h / .cpp | `GetClipboardFiles` und `InspectFiles`: untersuchen kopierte Dateien und erzeugen die anzuzeigenden Blöcke. |
| ClipWatch.h | Zentrale Includes für die Anwendung. |
| framework.h / pch.h | Precompiled-Header und Windows-Includes. |
| Resource.h / ClipWatch.rc | Ressourcen (Icons, Menü, Dialoge, Versionsinformationen). |

## Einstiegspunkt

Die Anwendung startet in `wWinMain`, welches die Fensterklasse registriert,
das Hauptfenster erzeugt und die Windows-Nachrichtenschleife ausführt.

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
  +InitInstance(hInstance, nCmdShow) : BOOL
  +WndProc(hWnd, message, wParam, lParam) : LRESULT
  +GetClipboardTextContent(hWnd) : std::wstring
  +SetClipboardTextContent(hWnd, text)
}

class ClipboardImage {
  +FromClipboard(hWnd, background) : ClipboardImage
  +FromFile(path, background, info) : ClipboardImage
  +Empty() : bool
  +Size() : SIZE
  +FitToWidth(maxWidth) : SIZE
  +Draw(hdc, dest)
}

class ContentView {
  +UpdateFonts()
  +Replace(first, blocks)
  +Layout(hdc, width)
  +Paint(hdc, origin, clip)
}

struct ContentBlock {
  +style : Style
  +text : wstring
  +properties : vector<Property>
  +image : ClipboardImage
}

class "FileInspector.cpp" as Inspector <<file>> {
  +GetClipboardFiles(hWnd) : ClipboardFiles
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

Main ..> ContentView : Layout / Paint
Main ..> Inspector : Worker-Thread
Main ..> WindowState : lädt / speichert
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

## Repository

Der Quellcode befindet sich unter
[github.com/kokolorix/ClipWatch](https://github.com/kokolorix/ClipWatch).
