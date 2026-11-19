/**
 * @file CodeStyles.cpp
 * @brief Implementation of the Scintilla set-up.
 */

#include "pch.h"
#include "CodeStyles.h"
#include "DfmLexer.h"
#include "Theme.h"
#include <ILexer.h>
#include <SciLexer.h>
#include <LexerModule.h>
#include <algorithm>
#include <string>
#include <utility>

#pragma comment(lib, "Imm32.lib")

// The Lexilla modules linked into ClipWatch; see ThirdParty/Lexilla.vcxproj.
extern const Lexilla::LexerModule lmCPP;
extern const Lexilla::LexerModule lmJSON;
extern const Lexilla::LexerModule lmHTML;
extern const Lexilla::LexerModule lmXML;
extern const Lexilla::LexerModule lmSQL;
extern const Lexilla::LexerModule lmPowerShell;
extern const Lexilla::LexerModule lmPython;
extern const Lexilla::LexerModule lmProps;
extern const Lexilla::LexerModule lmBatch;
extern const Lexilla::LexerModule lmMarkdown;
extern const Lexilla::LexerModule lmYAML;
extern const Lexilla::LexerModule lmPascal;
extern const Lexilla::LexerModule lmCss;

namespace
{
    /// Font of the code; Consolas has the same advances in italics.
    constexpr char kFontName[] = "Consolas";

    // All colours come from Theme::Colors(), so they follow light and dark.

    /// Mapping of a lexer style onto a token kind of the own scanners.
    using StyleMap = std::initializer_list<std::pair<int, TokenKind>>;

    const StyleMap kJsonStyles = {
        { SCE_JSON_NUMBER, TokenKind::Number },
        { SCE_JSON_STRING, TokenKind::String },
        { SCE_JSON_STRINGEOL, TokenKind::String },
        { SCE_JSON_PROPERTYNAME, TokenKind::Key },
        { SCE_JSON_ESCAPESEQUENCE, TokenKind::String },
        { SCE_JSON_LINECOMMENT, TokenKind::Comment },
        { SCE_JSON_BLOCKCOMMENT, TokenKind::Comment },
        { SCE_JSON_URI, TokenKind::String },
        { SCE_JSON_COMPACTIRI, TokenKind::String },
        { SCE_JSON_KEYWORD, TokenKind::Keyword },
        { SCE_JSON_LDKEYWORD, TokenKind::Keyword },
    };

    /// XML and HTML; the hypertext lexer marks the brackets as part of the tag.
    const StyleMap kMarkupStyles = {
        { SCE_H_TAG, TokenKind::TagName },
        { SCE_H_TAGUNKNOWN, TokenKind::TagName },
        { SCE_H_TAGEND, TokenKind::TagName },
        { SCE_H_ATTRIBUTE, TokenKind::AttributeName },
        { SCE_H_ATTRIBUTEUNKNOWN, TokenKind::AttributeName },
        { SCE_H_NUMBER, TokenKind::AttributeValue },
        { SCE_H_DOUBLESTRING, TokenKind::AttributeValue },
        { SCE_H_SINGLESTRING, TokenKind::AttributeValue },
        { SCE_H_VALUE, TokenKind::AttributeValue },
        { SCE_H_COMMENT, TokenKind::Comment },
        { SCE_H_ENTITY, TokenKind::Entity },
        { SCE_H_XMLSTART, TokenKind::TagBracket },
        { SCE_H_XMLEND, TokenKind::TagBracket },
        { SCE_H_QUESTION, TokenKind::TagBracket },
        { SCE_H_CDATA, TokenKind::CData },
        { SCE_H_SGML_DEFAULT, TokenKind::TagBracket },
        { SCE_H_SGML_COMMAND, TokenKind::TagName },
        { SCE_H_SGML_1ST_PARAM, TokenKind::AttributeName },
        { SCE_H_SGML_DOUBLESTRING, TokenKind::AttributeValue },
        { SCE_H_SGML_SIMPLESTRING, TokenKind::AttributeValue },
        { SCE_H_SGML_ENTITY, TokenKind::Entity },
        { SCE_H_SGML_COMMENT, TokenKind::Comment },
        // JavaScript inside <script>.
        { SCE_HJ_COMMENT, TokenKind::Comment },
        { SCE_HJ_COMMENTLINE, TokenKind::Comment },
        { SCE_HJ_COMMENTDOC, TokenKind::Comment },
        { SCE_HJ_NUMBER, TokenKind::Number },
        { SCE_HJ_KEYWORD, TokenKind::Keyword },
        { SCE_HJ_DOUBLESTRING, TokenKind::String },
        { SCE_HJ_SINGLESTRING, TokenKind::String },
        { SCE_HJ_STRINGEOL, TokenKind::String },
        { SCE_HJ_REGEX, TokenKind::String },
        { SCE_HJ_TEMPLATELITERAL, TokenKind::String },
    };

    /// C and C++, C#, JavaScript.
    const StyleMap kCStyles = {
        { SCE_C_COMMENT, TokenKind::Comment },
        { SCE_C_COMMENTLINE, TokenKind::Comment },
        { SCE_C_COMMENTDOC, TokenKind::Comment },
        { SCE_C_COMMENTLINEDOC, TokenKind::Comment },
        { SCE_C_COMMENTDOCKEYWORD, TokenKind::Comment },
        { SCE_C_COMMENTDOCKEYWORDERROR, TokenKind::Comment },
        { SCE_C_PREPROCESSORCOMMENT, TokenKind::Comment },
        { SCE_C_PREPROCESSORCOMMENTDOC, TokenKind::Comment },
        { SCE_C_TASKMARKER, TokenKind::Comment },
        { SCE_C_NUMBER, TokenKind::Number },
        { SCE_C_UUID, TokenKind::Number },
        { SCE_C_WORD, TokenKind::Keyword },
        { SCE_C_WORD2, TokenKind::Keyword },
        { SCE_C_STRING, TokenKind::String },
        { SCE_C_CHARACTER, TokenKind::String },
        { SCE_C_STRINGEOL, TokenKind::String },
        { SCE_C_VERBATIM, TokenKind::String },
        { SCE_C_REGEX, TokenKind::String },
        { SCE_C_STRINGRAW, TokenKind::String },
        { SCE_C_TRIPLEVERBATIM, TokenKind::String },
        { SCE_C_HASHQUOTEDSTRING, TokenKind::String },
        { SCE_C_USERLITERAL, TokenKind::String },
        { SCE_C_ESCAPESEQUENCE, TokenKind::String },
        { SCE_C_PREPROCESSOR, TokenKind::Preprocessor },
    };

    const StyleMap kSqlStyles = {
        { SCE_SQL_COMMENT, TokenKind::Comment },
        { SCE_SQL_COMMENTLINE, TokenKind::Comment },
        { SCE_SQL_COMMENTDOC, TokenKind::Comment },
        { SCE_SQL_COMMENTLINEDOC, TokenKind::Comment },
        { SCE_SQL_COMMENTDOCKEYWORD, TokenKind::Comment },
        { SCE_SQL_COMMENTDOCKEYWORDERROR, TokenKind::Comment },
        { SCE_SQL_SQLPLUS_COMMENT, TokenKind::Comment },
        { SCE_SQL_NUMBER, TokenKind::Number },
        { SCE_SQL_WORD, TokenKind::Keyword },
        { SCE_SQL_WORD2, TokenKind::Keyword },
        { SCE_SQL_USER1, TokenKind::Function },
        { SCE_SQL_STRING, TokenKind::String },
        { SCE_SQL_CHARACTER, TokenKind::String },
        { SCE_SQL_QUOTEDIDENTIFIER, TokenKind::Variable },
    };

    const StyleMap kPowerShellStyles = {
        { SCE_POWERSHELL_COMMENT, TokenKind::Comment },
        { SCE_POWERSHELL_COMMENTSTREAM, TokenKind::Comment },
        { SCE_POWERSHELL_COMMENTDOCKEYWORD, TokenKind::Comment },
        { SCE_POWERSHELL_STRING, TokenKind::String },
        { SCE_POWERSHELL_CHARACTER, TokenKind::String },
        { SCE_POWERSHELL_HERE_STRING, TokenKind::String },
        { SCE_POWERSHELL_HERE_CHARACTER, TokenKind::String },
        { SCE_POWERSHELL_NUMBER, TokenKind::Number },
        { SCE_POWERSHELL_VARIABLE, TokenKind::Variable },
        { SCE_POWERSHELL_KEYWORD, TokenKind::Keyword },
        { SCE_POWERSHELL_CMDLET, TokenKind::Function },
        { SCE_POWERSHELL_ALIAS, TokenKind::Function },
        { SCE_POWERSHELL_FUNCTION, TokenKind::Function },
    };

    const StyleMap kPythonStyles = {
        { SCE_P_COMMENTLINE, TokenKind::Comment },
        { SCE_P_COMMENTBLOCK, TokenKind::Comment },
        { SCE_P_NUMBER, TokenKind::Number },
        { SCE_P_STRING, TokenKind::String },
        { SCE_P_CHARACTER, TokenKind::String },
        { SCE_P_TRIPLE, TokenKind::String },
        { SCE_P_TRIPLEDOUBLE, TokenKind::String },
        { SCE_P_STRINGEOL, TokenKind::String },
        { SCE_P_FSTRING, TokenKind::String },
        { SCE_P_FCHARACTER, TokenKind::String },
        { SCE_P_FTRIPLE, TokenKind::String },
        { SCE_P_FTRIPLEDOUBLE, TokenKind::String },
        { SCE_P_WORD, TokenKind::Keyword },
        { SCE_P_WORD2, TokenKind::Keyword },
        { SCE_P_DECORATOR, TokenKind::Preprocessor },
        { SCE_P_CLASSNAME, TokenKind::Function },
        { SCE_P_DEFNAME, TokenKind::Function },
    };

    const StyleMap kPropsStyles = {
        { SCE_PROPS_COMMENT, TokenKind::Comment },
        { SCE_PROPS_SECTION, TokenKind::Keyword },
        { SCE_PROPS_DEFVAL, TokenKind::Preprocessor },
        { SCE_PROPS_KEY, TokenKind::Key },
    };

    const StyleMap kDfmStyles = {
        { SCE_DFM_KEYWORD, TokenKind::Keyword },
        { SCE_DFM_NAME, TokenKind::TagName },
        { SCE_DFM_CLASS, TokenKind::Function },
        { SCE_DFM_PROPERTY, TokenKind::Key },
        { SCE_DFM_STRING, TokenKind::String },
        { SCE_DFM_CHARACTER, TokenKind::String },
        { SCE_DFM_NUMBER, TokenKind::Number },
        { SCE_DFM_BINARY, TokenKind::CData },
    };

    const StyleMap kBatchStyles = {
        { SCE_BAT_COMMENT, TokenKind::Comment },
        { SCE_BAT_WORD, TokenKind::Keyword },
        { SCE_BAT_LABEL, TokenKind::Function },
        { SCE_BAT_HIDE, TokenKind::Preprocessor },
        { SCE_BAT_IDENTIFIER, TokenKind::Variable },
        { SCE_BAT_AFTER_LABEL, TokenKind::Comment },
    };

    const StyleMap kMarkdownStyles = {
        { SCE_MARKDOWN_STRONG1, TokenKind::TagName },
        { SCE_MARKDOWN_STRONG2, TokenKind::TagName },
        { SCE_MARKDOWN_EM1, TokenKind::TagName },
        { SCE_MARKDOWN_EM2, TokenKind::TagName },
        { SCE_MARKDOWN_HEADER1, TokenKind::Keyword },
        { SCE_MARKDOWN_HEADER2, TokenKind::Keyword },
        { SCE_MARKDOWN_HEADER3, TokenKind::Keyword },
        { SCE_MARKDOWN_HEADER4, TokenKind::Keyword },
        { SCE_MARKDOWN_HEADER5, TokenKind::Keyword },
        { SCE_MARKDOWN_HEADER6, TokenKind::Keyword },
        { SCE_MARKDOWN_ULIST_ITEM, TokenKind::Preprocessor },
        { SCE_MARKDOWN_OLIST_ITEM, TokenKind::Preprocessor },
        { SCE_MARKDOWN_BLOCKQUOTE, TokenKind::Preprocessor },
        { SCE_MARKDOWN_STRIKEOUT, TokenKind::Preprocessor },
        { SCE_MARKDOWN_HRULE, TokenKind::Preprocessor },
        { SCE_MARKDOWN_LINK, TokenKind::Function },
        { SCE_MARKDOWN_CODE, TokenKind::CData },
        { SCE_MARKDOWN_CODE2, TokenKind::CData },
        { SCE_MARKDOWN_CODEBK, TokenKind::CData },
    };

    const StyleMap kYamlStyles = {
        { SCE_YAML_COMMENT, TokenKind::Comment },
        { SCE_YAML_IDENTIFIER, TokenKind::Key },
        { SCE_YAML_KEYWORD, TokenKind::Keyword },
        { SCE_YAML_NUMBER, TokenKind::Number },
        { SCE_YAML_REFERENCE, TokenKind::Variable },
        { SCE_YAML_DOCUMENT, TokenKind::Preprocessor },
        { SCE_YAML_TEXT, TokenKind::String },
    };

    const StyleMap kPascalStyles = {
        { SCE_PAS_COMMENT, TokenKind::Comment },
        { SCE_PAS_COMMENT2, TokenKind::Comment },
        { SCE_PAS_COMMENTLINE, TokenKind::Comment },
        { SCE_PAS_PREPROCESSOR, TokenKind::Preprocessor },
        { SCE_PAS_PREPROCESSOR2, TokenKind::Preprocessor },
        { SCE_PAS_NUMBER, TokenKind::Number },
        { SCE_PAS_HEXNUMBER, TokenKind::Number },
        { SCE_PAS_WORD, TokenKind::Keyword },
        { SCE_PAS_STRING, TokenKind::String },
        { SCE_PAS_STRINGEOL, TokenKind::String },
        { SCE_PAS_CHARACTER, TokenKind::String },
        { SCE_PAS_MULTILINESTRING, TokenKind::String },
    };

    // Without property lists all properties are "unknown"; they look the same.
    const StyleMap kCssStyles = {
        { SCE_CSS_TAG, TokenKind::TagName },
        { SCE_CSS_CLASS, TokenKind::AttributeName },
        { SCE_CSS_ID, TokenKind::AttributeName },
        { SCE_CSS_ATTRIBUTE, TokenKind::AttributeName },
        { SCE_CSS_PSEUDOCLASS, TokenKind::Function },
        { SCE_CSS_UNKNOWN_PSEUDOCLASS, TokenKind::Function },
        { SCE_CSS_PSEUDOELEMENT, TokenKind::Function },
        { SCE_CSS_EXTENDED_PSEUDOCLASS, TokenKind::Function },
        { SCE_CSS_EXTENDED_PSEUDOELEMENT, TokenKind::Function },
        { SCE_CSS_IDENTIFIER, TokenKind::Key },
        { SCE_CSS_IDENTIFIER2, TokenKind::Key },
        { SCE_CSS_IDENTIFIER3, TokenKind::Key },
        { SCE_CSS_UNKNOWN_IDENTIFIER, TokenKind::Key },
        { SCE_CSS_EXTENDED_IDENTIFIER, TokenKind::Key },
        { SCE_CSS_COMMENT, TokenKind::Comment },
        { SCE_CSS_IMPORTANT, TokenKind::Keyword },
        { SCE_CSS_DIRECTIVE, TokenKind::Preprocessor },
        { SCE_CSS_GROUP_RULE, TokenKind::Preprocessor },
        { SCE_CSS_DOUBLESTRING, TokenKind::String },
        { SCE_CSS_SINGLESTRING, TokenKind::String },
        { SCE_CSS_VARIABLE, TokenKind::Variable },
    };

    /// @brief Colour and slant of a token kind on one style.
    void SetStyle(const Sci& sci, int style, TokenKind kind)
    {
        sci(SCI_STYLESETFORE, static_cast<uptr_t>(style), static_cast<sptr_t>(TokenColour(kind)));
        sci(SCI_STYLESETITALIC, static_cast<uptr_t>(style), TokenItalic(kind) ? 1 : 0);
    }

    /// @brief The default style everything else is reset to.
    void SetDefaultStyle(const Sci& sci, int pointSize)
    {
        sci(SCI_STYLESETFONT, STYLE_DEFAULT, kFontName);
        sci(SCI_STYLESETSIZEFRACTIONAL, STYLE_DEFAULT, static_cast<sptr_t>(pointSize) * SC_FONT_SIZE_MULTIPLIER);
        sci(SCI_STYLESETFORE, STYLE_DEFAULT, static_cast<sptr_t>(Theme::Colors().text));
        sci(SCI_STYLESETBACK, STYLE_DEFAULT, static_cast<sptr_t>(Theme::Colors().window));
        sci(SCI_STYLECLEARALL);
    }

    /// @brief Margins, caret line and brace colours; after SCI_STYLECLEARALL.
    void SetEditorExtras(const Sci& sci)
    {
        const Palette& colours = Theme::Colors();
        sci(SCI_STYLESETFORE, STYLE_LINENUMBER, static_cast<sptr_t>(colours.lineNumber));
        sci(SCI_STYLESETBACK, STYLE_LINENUMBER, static_cast<sptr_t>(colours.marginBack));

        sci(SCI_STYLESETBOLD, STYLE_BRACELIGHT, 1);
        sci(SCI_STYLESETBACK, STYLE_BRACELIGHT, static_cast<sptr_t>(colours.braceLight));
        sci(SCI_STYLESETFORE, STYLE_BRACEBAD, static_cast<sptr_t>(colours.braceBad));

        // Text shown after a folded line.
        sci(SCI_STYLESETFORE, STYLE_FOLDDISPLAYTEXT, static_cast<sptr_t>(colours.lineNumber));

        // View > Show symbol > Show indent guide.
        sci(SCI_STYLESETFORE, STYLE_INDENTGUIDE, static_cast<sptr_t>(colours.indentGuide));
        sci(SCI_STYLESETBACK, STYLE_INDENTGUIDE, static_cast<sptr_t>(colours.window));
    }

    /// @brief An RGBA colour as Scintilla's element APIs expect it.
    constexpr sptr_t Rgba(COLORREF colour, int alpha) noexcept
    {
        return static_cast<sptr_t>(colour) | (static_cast<sptr_t>(alpha) << 24);
    }

    /// @brief An invisible character and the abbreviation shown for it.
    struct NonPrinting
    {
        char32_t    codePoint;
        const char* abbreviation;
    };

    /**
     * Characters that take no or little visible space and are easily
     * confused with a space or nothing at all; the abbreviations of their
     * Unicode names, as Notepad++ shows them. LS and PS are line ends in
     * Unicode and count as control characters, as do the C1 controls.
     */
    constexpr NonPrinting kNonPrinting[] = {
        { 0x00A0, "NBSP" },   { 0x00AD, "SHY" },    { 0x061C, "ALM" },    { 0x1680, "OSPM" },
        { 0x180E, "MVS" },    { 0x2000, "NQSP" },   { 0x2001, "MQSP" },   { 0x2002, "ENSP" },
        { 0x2003, "EMSP" },   { 0x2004, "3/MSP" },  { 0x2005, "4/MSP" },  { 0x2006, "6/MSP" },
        { 0x2007, "FSP" },    { 0x2008, "PSP" },    { 0x2009, "THSP" },   { 0x200A, "HSP" },
        { 0x200B, "ZWSP" },   { 0x200C, "ZWNJ" },   { 0x200D, "ZWJ" },    { 0x200E, "LRM" },
        { 0x200F, "RLM" },    { 0x202A, "LRE" },    { 0x202B, "RLE" },    { 0x202C, "PDF" },
        { 0x202D, "LRO" },    { 0x202E, "RLO" },    { 0x202F, "NNBSP" },  { 0x205F, "MMSP" },
        { 0x2060, "WJ" },     { 0x2061, "(FA)" },   { 0x2062, "(IT)" },   { 0x2063, "(IS)" },
        { 0x2064, "(IP)" },   { 0x2066, "LRI" },    { 0x2067, "RLI" },    { 0x2068, "FSI" },
        { 0x2069, "PDI" },    { 0x206A, "ISS" },    { 0x206B, "ASS" },    { 0x206C, "IAFS" },
        { 0x206D, "AAFS" },   { 0x206E, "NADS" },   { 0x206F, "NODS" },   { 0x3000, "IDSP" },
        { 0xFEFF, "ZWNBSP" }, { 0xFFF9, "IAA" },    { 0xFFFA, "IAS" },    { 0xFFFB, "IAT" },
    };

    /// @brief One code point (below U+10000) as UTF-8, for Scintilla's representation keys.
    std::string Utf8(char32_t codePoint)
    {
        std::string text;
        if (codePoint < 0x80)
        {
            text += static_cast<char>(codePoint);
        }
        else if (codePoint < 0x800)
        {
            text += static_cast<char>(0xC0 | (codePoint >> 6));
            text += static_cast<char>(0x80 | (codePoint & 0x3F));
        }
        else
        {
            text += static_cast<char>(0xE0 | (codePoint >> 12));
            text += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
            text += static_cast<char>(0x80 | (codePoint & 0x3F));
        }
        return text;
    }

    /// @brief Shows @p key as @p text, in a blob of @p colour.
    void SetColouredBlob(const Sci& sci, const std::string& key, const char* text, COLORREF colour)
    {
        sci(SCI_SETREPRESENTATION, reinterpret_cast<uptr_t>(key.c_str()), reinterpret_cast<sptr_t>(text));
        sci(SCI_SETREPRESENTATIONAPPEARANCE, reinterpret_cast<uptr_t>(key.c_str()),
            SC_REPRESENTATION_BLOB | SC_REPRESENTATION_COLOUR);
        sci(SCI_SETREPRESENTATIONCOLOUR, reinterpret_cast<uptr_t>(key.c_str()), Rgba(colour, 255));
    }

    /**
     * @brief Makes @p key take (almost) no space and draw nothing.
     *
     * Scintilla has no "hidden" representation, and an empty one is not
     * allowed (its width is measured from the last character); a zero width
     * space drawn plain is what Notepad++ uses too.
     */
    void SetHidden(const Sci& sci, const std::string& key)
    {
        sci(SCI_SETREPRESENTATION, reinterpret_cast<uptr_t>(key.c_str()),
            reinterpret_cast<sptr_t>("\xE2\x80\x8B"));
        sci(SCI_SETREPRESENTATIONAPPEARANCE, reinterpret_cast<uptr_t>(key.c_str()), SC_REPRESENTATION_PLAIN);
    }
}

// --- Sci ---------------------------------------------------------------------

Sci::Sci(HWND hwnd) noexcept
    : m_hwnd(hwnd)
{
    if (hwnd != nullptr)
    {
        m_function = reinterpret_cast<SciFnDirect>(SendMessageW(hwnd, SCI_GETDIRECTFUNCTION, 0, 0));
        m_pointer = static_cast<sptr_t>(SendMessageW(hwnd, SCI_GETDIRECTPOINTER, 0, 0));
    }
}

sptr_t Sci::operator()(unsigned int message, uptr_t wParam, sptr_t lParam) const noexcept
{
    if (m_function != nullptr)
    {
        return m_function(m_pointer, message, wParam, lParam);
    }
    return m_hwnd != nullptr ? static_cast<sptr_t>(SendMessageW(m_hwnd, message, wParam, lParam)) : 0;
}

// --- Text conversion ---------------------------------------------------------

std::string ToUtf8(std::wstring_view text)
{
    if (text.empty())
    {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<std::size_t>(std::max(length, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length,
                        nullptr, nullptr);
    return result;
}

std::wstring FromUtf8(std::string_view text)
{
    if (text.empty())
    {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(std::max(length, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

// --- Set-up --------------------------------------------------------------------

void ConfigureEditor(const Sci& sci, int pointSize)
{
    sci(SCI_SETCODEPAGE, SC_CP_UTF8);
    sci(SCI_SETUNDOCOLLECTION, 0);
    sci(SCI_SETREADONLY, 1);
    sci(SCI_USEPOPUP, SC_POPUP_NEVER);  // the window shows its own menu
    sci(SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DIRECTWRITE);
    sci(SCI_SETTABWIDTH, 4);
    sci(SCI_SETSCROLLWIDTH, 1);
    sci(SCI_SETSCROLLWIDTHTRACKING, 1);
    sci(SCI_SETMULTIPLESELECTION, 1);
    sci(SCI_SETWRAPVISUALFLAGS, SC_WRAPVISUALFLAG_END);

    SetDefaultStyle(sci, pointSize);
    SetEditorExtras(sci);

    sci(SCI_SETCARETLINEVISIBLEALWAYS, 1);

    // Margin 0: line numbers; margin 1: unused; margin 2: folding.
    sci(SCI_SETMARGINS, 3);
    sci(SCI_SETMARGINTYPEN, 0, SC_MARGIN_NUMBER);
    sci(SCI_SETMARGINWIDTHN, 1, 0);
    sci(SCI_SETMARGINTYPEN, 2, SC_MARGIN_SYMBOL);
    sci(SCI_SETMARGINMASKN, 2, static_cast<sptr_t>(SC_MASK_FOLDERS));
    sci(SCI_SETMARGINSENSITIVEN, 2, 1);

    // Boxes with tree lines, as in Visual Studio and Notepad++.
    const std::pair<int, int> markers[] = {
        { SC_MARKNUM_FOLDEROPEN, SC_MARK_BOXMINUS },
        { SC_MARKNUM_FOLDER, SC_MARK_BOXPLUS },
        { SC_MARKNUM_FOLDERSUB, SC_MARK_VLINE },
        { SC_MARKNUM_FOLDERTAIL, SC_MARK_LCORNER },
        { SC_MARKNUM_FOLDEREND, SC_MARK_BOXPLUSCONNECTED },
        { SC_MARKNUM_FOLDEROPENMID, SC_MARK_BOXMINUSCONNECTED },
        { SC_MARKNUM_FOLDERMIDTAIL, SC_MARK_TCORNER },
    };
    for (const auto& [number, symbol] : markers)
    {
        sci(SCI_MARKERDEFINE, static_cast<uptr_t>(number), symbol);
    }
    sci(SCI_SETAUTOMATICFOLD, SC_AUTOMATICFOLD_SHOW | SC_AUTOMATICFOLD_CLICK | SC_AUTOMATICFOLD_CHANGE);
    sci(SCI_SETFOLDFLAGS, SC_FOLDFLAG_LINEAFTER_CONTRACTED);
    sci(SCI_FOLDDISPLAYTEXTSETSTYLE, SC_FOLDDISPLAYTEXT_BOXED);
    sci(SCI_SETDEFAULTFOLDDISPLAYTEXT, 0, "...");

    sci(SCI_INDICSETSTYLE, kFindIndicator, INDIC_ROUNDBOX);
    sci(SCI_INDICSETALPHA, kFindIndicator, 110);
    sci(SCI_INDICSETOUTLINEALPHA, kFindIndicator, 230);
    sci(SCI_INDICSETUNDER, kFindIndicator, 1);

    sci(SCI_INDICSETSTYLE, kWordIndicator, INDIC_ROUNDBOX);
    sci(SCI_INDICSETALPHA, kWordIndicator, 50);
    sci(SCI_INDICSETOUTLINEALPHA, kWordIndicator, 140);
    sci(SCI_INDICSETUNDER, kWordIndicator, 1);

    ApplyEditorColours(sci);
}

void ApplyEditorColours(const Sci& sci)
{
    const Palette& colours = Theme::Colors();

    sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, Rgba(colours.caretLine, 255));
    sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_INACTIVE_BACK, Rgba(colours.codeInactiveSelection, 255));
    if (Theme::IsDark())
    {
        sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET, Rgba(colours.text, 255));
        sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK, Rgba(colours.selection, 255));
    }
    else
    {
        // Scintilla's own defaults, as before there was a dark mode.
        sci(SCI_RESETELEMENTCOLOUR, SC_ELEMENT_CARET);
        sci(SCI_RESETELEMENTCOLOUR, SC_ELEMENT_SELECTION_BACK);
    }

    sci(SCI_SETMARGINBACKN, 2, static_cast<sptr_t>(colours.marginBack));
    sci(SCI_SETFOLDMARGINCOLOUR, 1, static_cast<sptr_t>(colours.marginBack));
    sci(SCI_SETFOLDMARGINHICOLOUR, 1, static_cast<sptr_t>(colours.marginBack));
    for (const int number : { SC_MARKNUM_FOLDEROPEN, SC_MARKNUM_FOLDER, SC_MARKNUM_FOLDERSUB, SC_MARKNUM_FOLDERTAIL,
                              SC_MARKNUM_FOLDEREND, SC_MARKNUM_FOLDEROPENMID, SC_MARKNUM_FOLDERMIDTAIL })
    {
        sci(SCI_MARKERSETFORE, static_cast<uptr_t>(number), static_cast<sptr_t>(colours.foldFore));
        sci(SCI_MARKERSETBACK, static_cast<uptr_t>(number), static_cast<sptr_t>(colours.foldBack));
    }

    sci(SCI_INDICSETFORE, kFindIndicator, static_cast<sptr_t>(colours.findMatch));
    sci(SCI_INDICSETFORE, kWordIndicator, static_cast<sptr_t>(colours.wordMatch));
}

void ApplySymbols(const Sci& sci, const SymbolOptions& options)
{
    const COLORREF colour = Theme::Colors().symbol;

    sci(SCI_SETVIEWWS, options.spaceTab ? SCWS_VISIBLEALWAYS : SCWS_INVISIBLE);
    sci(SCI_SETELEMENTCOLOUR, SC_ELEMENT_WHITE_SPACE, Rgba(colour, 255));
    sci(SCI_SETWHITESPACESIZE, 2);
    sci(SCI_SETVIEWEOL, options.endOfLine ? 1 : 0);
    sci(SCI_SETINDENTATIONGUIDES, options.indentGuide ? SC_IV_LOOKBOTH : SC_IV_NONE);
    sci(SCI_SETWRAPVISUALFLAGS, options.wrapSymbol ? SC_WRAPVISUALFLAG_END : SC_WRAPVISUALFLAG_NONE);

    // Back to Scintilla's own: control characters as blobs with their names,
    // invalid UTF-8 bytes as xHH.
    sci(SCI_CLEARALLREPRESENTATIONS);

    // Line ends: drawn only with SCI_SETVIEWEOL, then all in one colour
    // instead of that of the line's last style.
    SetColouredBlob(sci, "\r\n", "CRLF", colour);
    SetColouredBlob(sci, "\r", "CR", colour);
    SetColouredBlob(sci, "\n", "LF", colour);

    if (options.nonPrinting)
    {
        for (const NonPrinting& character : kNonPrinting)
        {
            SetColouredBlob(sci, Utf8(character.codePoint), character.abbreviation, colour);
        }
    }

    if (!options.controlChars)
    {
        // C0 without tab and the line ends, DEL, C1 (with NEL), LS and PS.
        for (char32_t c = 1; c < 0x20; ++c)  // NUL cannot be named through the API; it stays a blob
        {
            if (c != U'\t' && c != U'\n' && c != U'\r')
            {
                SetHidden(sci, Utf8(c));
            }
        }
        for (char32_t c = 0x7F; c < 0xA0; ++c)
        {
            SetHidden(sci, Utf8(c));
        }
        SetHidden(sci, Utf8(0x2028));
        SetHidden(sci, Utf8(0x2029));
    }
}

void ConfigureMiniMap(const Sci& sci, int pointSize)
{
    sci(SCI_SETCODEPAGE, SC_CP_UTF8);
    sci(SCI_SETUNDOCOLLECTION, 0);
    sci(SCI_SETREADONLY, 1);
    sci(SCI_USEPOPUP, SC_POPUP_NEVER);
    sci(SCI_SETTECHNOLOGY, SC_TECHNOLOGY_DIRECTWRITE);
    sci(SCI_SETTABWIDTH, 4);
    sci(SCI_SETZOOM, static_cast<uptr_t>(-10));  // Scintilla keeps it legible at 2 points
    sci(SCI_SETVSCROLLBAR, 0);
    sci(SCI_SETHSCROLLBAR, 0);
    sci(SCI_SETCARETSTYLE, CARETSTYLE_INVISIBLE);
    sci(SCI_SETCURSOR, static_cast<uptr_t>(SC_CURSORARROW));
    sci(SCI_SETENDATLASTLINE, 0);
    for (int margin = 0; margin < 5; ++margin)
    {
        sci(SCI_SETMARGINWIDTHN, static_cast<uptr_t>(margin), 0);
    }

    SetDefaultStyle(sci, pointSize);

    sci(SCI_MARKERDEFINE, kViewMarker, SC_MARK_BACKGROUND);

    sci(SCI_INDICSETSTYLE, kFindIndicator, INDIC_FULLBOX);
    sci(SCI_INDICSETALPHA, kFindIndicator, 200);
    sci(SCI_INDICSETOUTLINEALPHA, kFindIndicator, 255);

    ApplyMiniMapColours(sci);
}

void ApplyMiniMapColours(const Sci& sci)
{
    const Palette& colours = Theme::Colors();
    sci(SCI_MARKERSETBACK, kViewMarker, static_cast<sptr_t>(colours.viewBack));
    sci(SCI_INDICSETFORE, kFindIndicator, static_cast<sptr_t>(colours.findMatch));
}

bool HasLexer(Language language) noexcept
{
    switch (language)
    {
    case Language::Json:
    case Language::Xml:
    case Language::Html:
    case Language::Cpp:
    case Language::CSharp:
    case Language::JavaScript:
    case Language::Sql:
    case Language::PowerShell:
    case Language::Python:
    case Language::Ini:
    case Language::Dfm:
    case Language::Batch:
    case Language::Markdown:
    case Language::Yaml:
    case Language::Pascal:
    case Language::Css:
        return true;
    default:
        return false;
    }
}

void ApplyLanguage(const Sci& sci, Language language, int pointSize)
{
    const Lexilla::LexerModule* module = nullptr;
    const StyleMap* styles = nullptr;
    switch (language)
    {
    case Language::Json:       module = &lmJSON; styles = &kJsonStyles; break;
    case Language::Xml:        module = &lmXML; styles = &kMarkupStyles; break;
    case Language::Html:       module = &lmHTML; styles = &kMarkupStyles; break;
    case Language::Cpp:
    case Language::CSharp:
    case Language::JavaScript: module = &lmCPP; styles = &kCStyles; break;
    case Language::Sql:        module = &lmSQL; styles = &kSqlStyles; break;
    case Language::PowerShell: module = &lmPowerShell; styles = &kPowerShellStyles; break;
    case Language::Python:     module = &lmPython; styles = &kPythonStyles; break;
    case Language::Ini:        module = &lmProps; styles = &kPropsStyles; break;
    case Language::Dfm:        module = &lmDfm; styles = &kDfmStyles; break;
    case Language::Batch:      module = &lmBatch; styles = &kBatchStyles; break;
    case Language::Markdown:   module = &lmMarkdown; styles = &kMarkdownStyles; break;
    case Language::Yaml:       module = &lmYAML; styles = &kYamlStyles; break;
    case Language::Pascal:     module = &lmPascal; styles = &kPascalStyles; break;
    case Language::Css:        module = &lmCss; styles = &kCssStyles; break;
    default:                   break;
    }

    // Scintilla takes ownership of the lexer and releases the previous one.
    sci(SCI_SETILEXER, 0, module != nullptr ? module->Create() : nullptr);

    // Colours of the previous language must not survive. The extras only
    // matter in the editor; the minimap shows neither margins nor braces.
    SetDefaultStyle(sci, pointSize);
    SetEditorExtras(sci);

    if (module == nullptr)
    {
        if (language == Language::Csv)
        {
            // Container styling: style number = token kind.
            for (int kind = 1; kind <= static_cast<int>(TokenKind::Column5); ++kind)
            {
                SetStyle(sci, kind, static_cast<TokenKind>(kind));
            }
        }
        return;
    }

    for (const auto& [style, kind] : *styles)
    {
        SetStyle(sci, style, kind);
    }

    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold"), "1");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.compact"), "0");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.comment"), "1");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.preprocessor"), "1");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.html"), "1");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.quotes.python"), "1");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.json.allow.comments"), "1");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.json.escape.sequence"), "1");
    // Fragments rarely carry the #defines: grey out nothing.
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.cpp.track.preprocessor"), "0");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.cpp.escape.sequence"), "1");
    if (language == Language::JavaScript)
    {
        sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.cpp.backquoted.strings"), "1");
        sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.cpp.allow.dollars"), "1");
    }
    if (language == Language::CSharp)
    {
        sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.cpp.verbatim.strings.allow.escapes"), "0");
        sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.cpp.triplequoted.strings"), "1");
    }

    // Pascal: read, write, index, ... only as keywords in property declarations.
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.pascal.smart.highlighting"), "1");
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("fold.comment.yaml"), "1");
    // Markdown: the whole heading, not just the #.
    sci(SCI_SETPROPERTY, reinterpret_cast<uptr_t>("lexer.markdown.header.eolfill"), "1");

    // Markdown: headings and strong text bold, emphasis italic, as rendered.
    if (language == Language::Markdown)
    {
        for (const int style : { SCE_MARKDOWN_HEADER1, SCE_MARKDOWN_HEADER2, SCE_MARKDOWN_HEADER3,
                                 SCE_MARKDOWN_HEADER4, SCE_MARKDOWN_HEADER5, SCE_MARKDOWN_HEADER6,
                                 SCE_MARKDOWN_STRONG1, SCE_MARKDOWN_STRONG2 })
        {
            sci(SCI_STYLESETBOLD, static_cast<uptr_t>(style), 1);
        }
        sci(SCI_STYLESETITALIC, SCE_MARKDOWN_EM1, 1);
        sci(SCI_STYLESETITALIC, SCE_MARKDOWN_EM2, 1);
    }

    // HTML: set 0 are the element names, set 1 the JavaScript keywords.
    const std::string keywords = KeywordList(language);
    sci(SCI_SETKEYWORDS, language == Language::Html ? 1 : 0, keywords.c_str());

    // SQL: set 4 ("User Keywords 1") are the built-in functions.
    if (const std::string functions = FunctionList(language); !functions.empty())
    {
        sci(SCI_SETKEYWORDS, 4, functions.c_str());
    }

    sci(SCI_COLOURISE, 0, -1);
}

void StyleFromRuns(const Sci& sci, std::wstring_view text, const std::vector<SyntaxRun>& runs)
{
    // UTF-8 offset of every UTF-16 offset; a surrogate pair is four bytes.
    std::vector<sptr_t> offsets(text.size() + 1, 0);
    sptr_t bytes = 0;
    for (std::size_t i = 0; i < text.size(); ++i)
    {
        offsets[i] = bytes;
        const wchar_t c = text[i];
        bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : (c >= 0xD800 && c <= 0xDBFF) ? 4 : (c >= 0xDC00 && c <= 0xDFFF) ? 0 : 3;
    }
    offsets[text.size()] = bytes;

    sci(SCI_STARTSTYLING, 0, 0);
    sptr_t position = 0;
    for (const SyntaxRun& run : runs)
    {
        const std::size_t start = std::min<std::size_t>(run.start, text.size());
        const std::size_t end = std::min<std::size_t>(static_cast<std::size_t>(run.start) + run.length, text.size());
        if (offsets[start] > position)
        {
            sci(SCI_SETSTYLING, static_cast<uptr_t>(offsets[start] - position), 0);
        }
        if (offsets[end] > offsets[start])
        {
            sci(SCI_SETSTYLING, static_cast<uptr_t>(offsets[end] - offsets[start]), static_cast<sptr_t>(run.kind));
        }
        position = std::max(position, offsets[end]);
    }
    if (bytes > position)
    {
        sci(SCI_SETSTYLING, static_cast<uptr_t>(bytes - position), 0);
    }
}
