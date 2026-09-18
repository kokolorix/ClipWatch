# ClipWatch

ClipWatch ist ein kleines Windows-Desktop-Dienstprogramm, das die
Systemzwischenablage überwacht und deren aktuellen Textinhalt im
Hauptfenster der Anwendung anzeigt.

## Funktionsübersicht

- Registriert das Hauptfenster als Clipboard-Format-Listener
  (`AddClipboardFormatListener`), um über Änderungen der Zwischenablage
  informiert zu werden.
- Liest bei jeder Änderung den aktuellen Textinhalt
  (`CF_UNICODETEXT`) aus der Zwischenablage aus.
- Zeigt den ausgelesenen Text im Client-Bereich des Hauptfensters an.

## Aufbau

| Datei | Beschreibung |
|---|---|
| [ClipWatch.cpp](@ref ClipWatch.cpp) | Enthält den Einstiegspunkt `wWinMain`, die Fensterprozedur `WndProc` sowie die Hilfsfunktion `GetClipboardTextContent`. |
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
