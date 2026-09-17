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
In `Json` ist der ganze JSON - Parser enthalten.

## Build

Das Projekt wird mit Visual Studio über `ClipWatch.vcxproj` gebaut.

## Repository

Der Quellcode befindet sich unter
[github.com/kokolorix/ClipWatch](https://github.com/kokolorix/ClipWatch).
