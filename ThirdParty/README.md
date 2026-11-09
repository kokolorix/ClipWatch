# Fremdbibliotheken

| Bibliothek | Version | Quelle | Lizenz |
|---|---|---|---|
| Scintilla | 5.5.2 (Commit `c4f1619`) | [scintilla.org](https://www.scintilla.org), Spiegel [github.com/mirror/scintilla](https://github.com/mirror/scintilla) | `scintilla/License.txt` (HPND) |
| Lexilla | 5.5.4 (Tag `rel-5-5-4`) | [github.com/ScintillaOrg/lexilla](https://github.com/ScintillaOrg/lexilla) | `lexilla/License.txt` (HPND) |
| lunasvg | 3.5.0 (Tag `v3.5.0`) | [github.com/sammycage/lunasvg](https://github.com/sammycage/lunasvg) | `lunasvg/License.txt` (MIT) |
| plutovg | 1.3.1 (Submodul von lunasvg `v3.5.0`) | [github.com/sammycage/plutovg](https://github.com/sammycage/plutovg) | `lunasvg/plutovg/License.txt` (MIT), Rasterizer aus FreeType: `lunasvg/plutovg/source/FTL.TXT` |
| WebView2 SDK (NuGet, **nicht** im Repository) | 1.0.4258.31 | [nuget.org/packages/Microsoft.Web.WebView2](https://www.nuget.org/packages/Microsoft.Web.WebView2), über `packages.config` | BSD-3-Clause (`LICENSE.txt` im Paket) |
| SaxonC-HE (optional, **nicht** im Repository) | 13.1.1 | [saxonica.com/download/c.xml](https://www.saxonica.com/download/c.xml), Datei `SaxonCHE-windows-x86_64-13-1-1.zip` | MPL 2.0, `saxonc/notices/LICENSE.txt` |

Alle werden unverändert aus dem Quellcode als **statische Bibliotheken**
gebaut (`Scintilla.vcxproj`, `Lexilla.vcxproj`; Win32, x64, ARM64) und über
Projektverweise in `ClipWatch.exe` gelinkt. ClipWatch registriert die
Fensterklasse mit `Scintilla_RegisterClasses` und erzeugt die Lexer direkt
über ihre `LexerModule`-Objekte (`CodeStyles.cpp`), ohne Lexillas Katalog.

lunasvg und plutovg baut `LunaSvg.vcxproj` zusammen in eine statische
Bibliothek (`LUNASVG_BUILD_STATIC`, `PLUTOVG_BUILD_STATIC`; die `.c`-Dateien
von plutovg als C11). `SvgPreview.cpp` rendert damit SVG-Dateien und -Text.
lunasvg lädt beim ersten Text-Element die Schriften aus `C:\Windows\Fonts`.

Das WebView2-SDK stellt Visual Studio beim Bauen aus NuGet nach `packages/`
wieder her. `ClipWatch.vcxproj` setzt `WebView2LoaderPreference` auf `Static`:
der Loader (`WebView2LoaderStatic.lib`) wird in `ClipWatch.exe` gelinkt, es
braucht keine `WebView2Loader.dll` daneben. Die Runtime selbst (Edge WebView2)
gehört zu Windows 10 und 11; `WebPreview.cpp` zeigt damit Markdown und HTML.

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

## SaxonC-HE (XPath-Filter, optional)

Der XPath-Filter (`XPathEngine.cpp`) wertet XPath 3.1 mit SaxonC-HE aus.
SaxonC ist mit GraalVM zu nativem Code kompiliert; die Kern-DLL
`saxonc-core-he.dll` ist etwa 100 MB groß. Darum liegt das SDK **nicht** im
Repository (`.gitignore`: `ThirdParty/saxonc/`), und ClipWatch lässt sich
ohne es bauen, dann eben ohne XPath-Engine.

1. `SaxonCHE-windows-x86_64-13-1-1.zip` von
   [saxonica.com/download/c.xml](https://www.saxonica.com/download/c.xml)
   holen (nur Windows x64; ARM64 und x86 gibt es nicht).
2. Den **ganzen Inhalt** des ZIP nach `ThirdParty/saxonc/` entpacken, so
   dass es `ThirdParty/saxonc/src/`, `ThirdParty/saxonc/SaxonCHE/` und
   `ThirdParty/saxonc/SaxonCCoreHE/` gibt.
3. ClipWatch für x64 bauen. `ClipWatch.vcxproj` erkennt das SDK
   (`SaxonCEnabled`: `src/include/saxonc/SaxonProcessor.h` und
   `SaxonCCoreHE/lib/saxonc-core-he.lib` vorhanden) und
   - kompiliert die C++-API aus `src/lib` (die Dateien der CMake-Liste des
     SDK, ohne `QName.cpp`) mit `SAXONC_STATIC_DEFINE` in die EXE, ohne
     Precompiled Header und ohne Warnungen. Saxonica rät ausdrücklich davon
     ab, die vorkompilierte `saxonc-he.dll` mit eigenem C++-Code zu nutzen
     (ABI); so entfällt diese DLL ganz.
   - linkt `saxonc-core-he.lib` mit `/DELAYLOAD:saxonc-core-he.dll`,
   - kopiert `SaxonCCoreHE/bin/saxonc-core-he.dll` neben die EXE.

   Die Build-Ausgabe meldet „XPath filter: with SaxonC-HE“.

Zur Laufzeit sucht ClipWatch `saxonc-core-he.dll` neben `ClipWatch.exe` oder
im Unterordner `saxonc\` und lädt sie erst bei der ersten Abfrage. Fehlt sie,
läuft alles andere wie bisher, und das Filterfenster nennt die fehlende
Datei. Sie braucht das Visual C++ 2015–2022 Redistributable (x64), wie
ClipWatch selbst.

Aktualisieren: neues ZIP nach `ThirdParty/saxonc/` entpacken (den alten
Inhalt vorher löschen), Version hier und in `README.md` nachführen und die
Quellenliste in `ClipWatch.vcxproj` (`ItemGroup Label="SaxonC"`) mit
`src/cmake/libsaxonc.cmake` vergleichen.
