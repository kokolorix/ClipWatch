/**
 * @file DfmLexer.cpp
 * @brief Implementation of the DFM lexer.
 */

#include "pch.h"
#include "DfmLexer.h"
#include <cassert>
#include <cctype>
#include <cstring>
#include <string>
#include <string_view>
#include <ILexer.h>
#include <Scintilla.h>
#include <SciLexer.h>
#include <WordList.h>
#include <LexAccessor.h>
#include <Accessor.h>
#include <StyleContext.h>
#include <CharacterSet.h>
#include <LexerModule.h>

using namespace Lexilla;

namespace
{
    /// Identifier of the lexer; Lexilla's own ones are below SCLEX_AUTOMATIC.
    constexpr int kSclexDfm = SCLEX_AUTOMATIC + 1;

    bool IsWordStart(int ch) noexcept
    {
        return IsASCII(ch) ? (std::isalpha(ch) != 0 || ch == '_') : ch >= 0x80;
    }

    bool IsWordChar(int ch) noexcept
    {
        // Property paths like Font.Name and qualified class names are one word.
        return IsWordStart(ch) || IsADigit(ch) || ch == '.';
    }

    /// Next character after blanks from @p position on the same line, 0 at its end.
    char NextOnLine(LexAccessor& styler, Sci_Position position)
    {
        for (;;)
        {
            const char ch = styler.SafeGetCharAt(position, '\n');
            if (ch != ' ' && ch != '\t')
            {
                return ch == '\r' || ch == '\n' ? '\0' : ch;
            }
            ++position;
        }
    }

    /// What the next identifier on an "object Name: TClass" line is.
    enum class Expect { None, Name, Colon, Class };

    void ColouriseDfm(Sci_PositionU startPos, Sci_Position length, int initStyle, WordList* [], Accessor& styler)
    {
        // Only binary data spans lines; everything else ends with its line.
        if (initStyle != SCE_DFM_BINARY)
        {
            initStyle = SCE_DFM_DEFAULT;
        }

        StyleContext sc(startPos, static_cast<Sci_PositionU>(length), initStyle, styler);
        bool firstToken = true;  // nothing but blanks before on this line
        bool wordFirst = false;  // the current word is the first token of its line
        Expect expect = Expect::None;

        // Gives the word that ends here its style.
        auto classify = [&]
        {
            char word[64];
            sc.GetCurrentLowered(word, sizeof(word));
            const auto is = [&](const char* keyword) { return std::strcmp(word, keyword) == 0; };
            if (wordFirst && (is("object") || is("inherited") || is("inline")))
            {
                sc.ChangeState(SCE_DFM_KEYWORD);
                expect = Expect::Name;
            }
            else if (wordFirst && (is("item") || is("end")))
            {
                sc.ChangeState(SCE_DFM_KEYWORD);
            }
            else if (expect == Expect::Name)
            {
                sc.ChangeState(SCE_DFM_NAME);
                expect = Expect::Colon;
            }
            else if (expect == Expect::Class)
            {
                sc.ChangeState(SCE_DFM_CLASS);
                expect = Expect::None;
            }
            else if (wordFirst && NextOnLine(styler, static_cast<Sci_Position>(sc.currentPos)) == '=')
            {
                sc.ChangeState(SCE_DFM_PROPERTY);
            }
            else if (is("true") || is("false") || is("nil"))
            {
                sc.ChangeState(SCE_DFM_KEYWORD);
            }
            sc.SetState(SCE_DFM_DEFAULT);
        };

        for (; sc.More(); sc.Forward())
        {
            if (sc.atLineStart)
            {
                firstToken = true;
                expect = Expect::None;
            }

            // End of the current token.
            switch (sc.state)
            {
            case SCE_DFM_OPERATOR:
                sc.SetState(SCE_DFM_DEFAULT);
                break;
            case SCE_DFM_STRING:
                if (sc.ch == '\'')
                {
                    if (sc.chNext == '\'')
                    {
                        sc.Forward();
                    }
                    else
                    {
                        sc.ForwardSetState(SCE_DFM_DEFAULT);
                    }
                }
                else if (sc.atLineEnd)
                {
                    sc.SetState(SCE_DFM_DEFAULT);
                }
                break;
            case SCE_DFM_CHARACTER:
                if (!IsADigit(sc.ch, 16) && !(sc.ch == '$' && sc.chPrev == '#'))
                {
                    sc.SetState(SCE_DFM_DEFAULT);
                }
                break;
            case SCE_DFM_NUMBER:
                if (!(IsAlphaNumeric(sc.ch) || sc.ch == '.' ||
                      ((sc.ch == '+' || sc.ch == '-') && (sc.chPrev == 'e' || sc.chPrev == 'E'))))
                {
                    sc.SetState(SCE_DFM_DEFAULT);
                }
                break;
            case SCE_DFM_IDENTIFIER:
                if (!IsWordChar(sc.ch))
                {
                    classify();
                }
                break;
            case SCE_DFM_BINARY:
                if (sc.ch == '}')
                {
                    sc.ForwardSetState(SCE_DFM_DEFAULT);
                }
                break;
            default:
                break;
            }

            // Start of a new token.
            if (sc.state == SCE_DFM_DEFAULT && !IsASpaceOrTab(sc.ch) && sc.ch != '\r' && sc.ch != '\n')
            {
                wordFirst = firstToken;
                firstToken = false;
                if (sc.ch == '\'')
                {
                    sc.SetState(SCE_DFM_STRING);
                }
                else if (sc.ch == '#')
                {
                    sc.SetState(SCE_DFM_CHARACTER);
                }
                else if (sc.ch == '{')
                {
                    sc.SetState(SCE_DFM_BINARY);
                }
                else if (IsADigit(sc.ch) || ((sc.ch == '-' || sc.ch == '+') && IsADigit(sc.chNext)) ||
                         (sc.ch == '$' && IsADigit(sc.chNext, 16)))
                {
                    sc.SetState(SCE_DFM_NUMBER);
                }
                else if (IsWordStart(sc.ch))
                {
                    sc.SetState(SCE_DFM_IDENTIFIER);
                }
                else
                {
                    if (sc.ch == ':' && expect == Expect::Colon)
                    {
                        expect = Expect::Class;
                    }
                    sc.SetState(SCE_DFM_OPERATOR);
                }
            }
        }
        if (sc.state == SCE_DFM_IDENTIFIER)
        {
            classify();
        }
        sc.Complete();
    }

    /// Change of the nesting at @p position: +1 for an opening, -1 for a closing token.
    int FoldChange(Accessor& styler, Sci_Position position, char ch, int style)
    {
        switch (style)
        {
        case SCE_DFM_OPERATOR:
            if (ch == '(' || ch == '[' || ch == '<')
            {
                return 1;
            }
            if (ch == ')' || ch == ']' || ch == '>')
            {
                return -1;
            }
            return 0;
        case SCE_DFM_BINARY:
            return ch == '{' ? 1 : ch == '}' ? -1 : 0;
        case SCE_DFM_KEYWORD:
            if (position > 0 && styler.StyleAt(position - 1) == SCE_DFM_KEYWORD)
            {
                return 0;  // inside the word
            }
            switch (MakeLowerCase(ch))
            {
            case 'o':   // object
            case 'i':   // inherited, inline, item
                return 1;
            case 'e':   // end
                return -1;
            default:    // true, false, nil
                return 0;
            }
        default:
            return 0;
        }
    }

    void FoldDfm(Sci_PositionU startPos, Sci_Position length, int, WordList* [], Accessor& styler)
    {
        const Sci_PositionU endPos = startPos + static_cast<Sci_PositionU>(length);
        Sci_Position line = styler.GetLine(static_cast<Sci_Position>(startPos));

        // As LexCPP: the level of a line in the low 16 bits, of the next one in the high.
        int levelCurrent = SC_FOLDLEVELBASE;
        if (line > 0)
        {
            levelCurrent = styler.LevelAt(line - 1) >> 16;
        }
        int levelNext = levelCurrent;

        for (Sci_PositionU i = startPos; i < endPos; ++i)
        {
            const char ch = styler[static_cast<Sci_Position>(i)];
            const char chNext = styler.SafeGetCharAt(static_cast<Sci_Position>(i + 1));
            const int style = styler.StyleAt(static_cast<Sci_Position>(i));
            levelNext += FoldChange(styler, static_cast<Sci_Position>(i), ch, style);
            if (levelNext < SC_FOLDLEVELBASE)
            {
                levelNext = SC_FOLDLEVELBASE;  // a fragment with more ends than starts
            }

            const bool atEOL = (ch == '\r' && chNext != '\n') || ch == '\n';
            if (atEOL || i + 1 == endPos)
            {
                // A closing line ("end", "end>", "'last')") belongs to its block,
                // so a folded component shows just its first line.
                int level = levelCurrent | (levelNext << 16);
                if (levelNext > levelCurrent)
                {
                    level |= SC_FOLDLEVELHEADERFLAG;
                }
                if (level != styler.LevelAt(line))
                {
                    styler.SetLevel(line, level);
                }
                ++line;
                levelCurrent = levelNext;
            }
        }
    }

    const char* const kWordListDescriptions[] = { nullptr };
}

const LexerModule lmDfm(kSclexDfm, ColouriseDfm, "dfm", FoldDfm, kWordListDescriptions);
