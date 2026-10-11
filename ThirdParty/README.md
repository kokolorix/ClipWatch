# Fremdbibliotheken

| Bibliothek | Version | Quelle | Lizenz |
|---|---|---|---|
| Scintilla | 5.5.2 (Commit `c4f1619`) | [scintilla.org](https://www.scintilla.org), Spiegel [github.com/mirror/scintilla](https://github.com/mirror/scintilla) | `scintilla/License.txt` (HPND) |
| Lexilla | 5.5.4 (Tag `rel-5-5-4`) | [github.com/ScintillaOrg/lexilla](https://github.com/ScintillaOrg/lexilla) | `lexilla/License.txt` (HPND) |

Beide werden unverändert aus dem Quellcode als **statische Bibliotheken**
gebaut (`Scintilla.vcxproj`, `Lexilla.vcxproj`; Win32, x64, ARM64) und über
Projektverweise in `ClipWatch.exe` gelinkt. ClipWatch registriert die
Fensterklasse mit `Scintilla_RegisterClasses` und erzeugt die Lexer direkt
über ihre `LexerModule`-Objekte (`CodeStyles.cpp`), ohne Lexillas Katalog.

## Enthalten

- **Scintilla:** `include/`, `src/` und aus `win32/` nur `PlatWin`,
  `ScintillaWin`, `HanjaDic` (ohne `ScintillaDLL.cxx`, das nur die DLL braucht).
- **Lexilla:** `include/`, `lexlib/` und aus `lexers/` nur die Lexer, die
  ClipWatch nutzt: `LexCPP` (C/C++, C#, JavaScript), `LexJSON`, `LexHTML`
  (HTML und XML), `LexSQL`, `LexPowerShell`, `LexPython`, `LexProps` (INI),
  `LexBatch`, `LexMarkdown`, `LexYAML`, `LexPascal` (Delphi) und `LexCSS`.

## Aktualisieren

1. Neue Version von scintilla.org (`scintillaXXX.zip`) bzw. Lexilla holen.
2. Die oben genannten Dateien ersetzen; neue `.cxx`-Dateien in `src/` bzw.
   `lexlib/` in `Scintilla.vcxproj` bzw. `Lexilla.vcxproj` eintragen.
3. Version und Commit in dieser Tabelle nachführen.

## Einen Lexer hinzufügen

1. `lexilla/lexers/LexXyz.cxx` hierher kopieren und in `Lexilla.vcxproj`
   eintragen.
2. In `CodeStyles.cpp` das Modul deklarieren
   (`extern const Lexilla::LexerModule lmXyz;`), in `ApplyLanguage` der
   Sprache zuordnen und eine Stil-Tabelle (Lexer-Stil → `TokenKind`) anlegen.
3. Für die automatische Erkennung die Sprache in `SyntaxHighlighter` ergänzen.

Eigene Lexer, die Lexilla nicht hat (Delphi-Formulare: `DfmLexer.cpp`),
liegen im Projekt selbst und nutzen nur `lexlib`; Lexilla bleibt unverändert.
