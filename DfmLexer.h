/**
 * @file DfmLexer.h
 * @brief Lexilla lexer for Delphi forms in text form (DFM, LFM, FMX).
 *
 * Lexilla has no lexer for form files, and the Pascal lexer does not fit:
 * it would take the binary data in braces for comments and folds on
 * begin/end, not on object/end. This one colours like ScanDfm in
 * SyntaxHighlighter.cpp and folds
 *
 * - components: @c object, @c inherited, @c inline up to their @c end,
 * - collection items: @c item ... @c end, and the collection @c < ... @c >,
 * - lists @c ( ... @c ), sets @c [ ... @c ] and binary data @c { ... @c }
 *   that span lines.
 *
 * So the fold levels of CodeWindow are the nesting of the components.
 */

#pragma once

namespace Lexilla
{
    class LexerModule;
}

/// Styles of the DFM lexer.
enum DfmStyle : int
{
    SCE_DFM_DEFAULT = 0,
    SCE_DFM_KEYWORD = 1,     ///< object, inherited, inline, item, end; True, False, nil.
    SCE_DFM_NAME = 2,        ///< Component name after object.
    SCE_DFM_CLASS = 3,       ///< Class name after the colon.
    SCE_DFM_PROPERTY = 4,    ///< Property name before '=', may contain dots.
    SCE_DFM_STRING = 5,      ///< 'text'
    SCE_DFM_CHARACTER = 6,   ///< #13, #$0A
    SCE_DFM_NUMBER = 7,
    SCE_DFM_IDENTIFIER = 8,  ///< Other identifiers: enumeration values, event handlers.
    SCE_DFM_BINARY = 9,      ///< { hex data }
    SCE_DFM_OPERATOR = 10,   ///< = : , + ( ) [ ] < >
};

/// The lexer module; Create() makes a lexer for SCI_SETILEXER.
extern const Lexilla::LexerModule lmDfm;
