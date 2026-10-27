# Fremdbibliotheken

| Bibliothek | Version | Quelle | Lizenz |
|---|---|---|---|
| Scintilla | 5.5.2 (Commit `c4f1619`) | [scintilla.org](https://www.scintilla.org), Spiegel [github.com/mirror/scintilla](https://github.com/mirror/scintilla) | `scintilla/License.txt` (HPND) |
| Lexilla | 5.5.4 (Tag `rel-5-5-4`) | [github.com/ScintillaOrg/lexilla](https://github.com/ScintillaOrg/lexilla) | `lexilla/License.txt` (HPND) |
| lunasvg | 3.5.0 (Tag `v3.5.0`) | [github.com/sammycage/lunasvg](https://github.com/sammycage/lunasvg) | `lunasvg/License.txt` (MIT) |
| plutovg | 1.3.1 (Submodul von lunasvg `v3.5.0`) | [github.com/sammycage/plutovg](https://github.com/sammycage/plutovg) | `lunasvg/plutovg/License.txt` (MIT), Rasterizer aus FreeType: `lunasvg/plutovg/source/FTL.TXT` |

Alle werden unverändert aus dem Quellcode als **statische Bibliotheken**
gebaut (`Scintilla.vcxproj`, `Lexilla.vcxproj`; Win32, x64, ARM64) und über
Projektverweise in `ClipWatch.exe` gelinkt. ClipWatch registriert die
Fensterklasse mit `Scintilla_RegisterClasses` und erzeugt die Lexer direkt
über ihre `LexerModule`-Objekte (`CodeStyles.cpp`), ohne Lexillas Katalog.

lunasvg und plutovg baut `LunaSvg.vcxproj` zusammen in eine statische
Bibliothek (`LUNASVG_BUILD_STATIC`, `PLUTOVG_BUILD_STATIC`; die `.c`-Dateien
von plutovg als C11). `SvgPreview.cpp` rendert damit SVG-Dateien und -Text.
lunasvg lädt beim ersten Text-Element die Schriften aus `C:\Windows\Fonts`.

## Enthalten

- **Scintilla:** `include/`, `src/` und aus `win32/` nur `PlatWin`,
  `ScintillaWin`, `HanjaDic` (ohne `ScintillaDLL.cxx`, das nur die DLL braucht).
- **Lexilla:** `include/`, `lexlib/` und aus `lexers/` nur die Lexer, die
  ClipWatch nutzt: `LexCPP` (C/C++, C#, JavaScript), `LexJSON`, `LexHTML`
  (HTML und XML), `LexSQL`, `LexPowerShell`, `LexPython`, `LexProps` (INI),
  `LexBatch`, `LexMarkdown`, `LexYAML`, `LexPascal` (Delphi) und `LexCSS`.
- **lunasvg:** `include/`, `source/`; **plutovg** (unter `lunasvg/plutovg/`):
  `include/`, `source/`. Ohne CMake-/Meson-Dateien und Beispiele.

## Aktualisieren

1. Neue Version von scintilla.org (`scintillaXXX.zip`) bzw. Lexilla holen.
2. Die oben genannten Dateien ersetzen; neue `.cxx`-Dateien in `src/` bzw.
   `lexlib/` in `Scintilla.vcxproj` bzw. `Lexilla.vcxproj` eintragen.
3. Version und Commit in dieser Tabelle nachführen.

lunasvg: das Tag mit `git clone --recurse-submodules --branch vX.Y.Z`
holen, `include/` und `source/` von lunasvg und plutovg ersetzen und neue
Quelldateien (siehe `CMakeLists.txt` beider) in `LunaSvg.vcxproj` eintragen.

## Einen Lexer hinzufügen

1. `lexilla/lexers/LexXyz.cxx` hierher kopieren und in `Lexilla.vcxproj`
   eintragen.
2. In `CodeStyles.cpp` das Modul deklarieren
   (`extern const Lexilla::LexerModule lmXyz;`), in `ApplyLanguage` der
   Sprache zuordnen und eine Stil-Tabelle (Lexer-Stil → `TokenKind`) anlegen.
3. Für die automatische Erkennung die Sprache in `SyntaxHighlighter` ergänzen.

Eigene Lexer, die Lexilla nicht hat (Delphi-Formulare: `DfmLexer.cpp`),
liegen im Projekt selbst und nutzen nur `lexlib`; Lexilla bleibt unverändert.
