#pragma once

#include <cstdint>

#include <QChar>
#include <QStringView>

// Word navigation that stops INSIDE an identifier: `GetChildChecked` is three
// words, `snake_case_x` is three, `v2Name` is two. Pure functions over the text
// rather than a cursor walker, so the rule can be read and tested on its own;
// the editor turns a stop into a QTextCursor move. The state machine mirrors
// Qt Creator's CamelCaseCursor, which is the behaviour a person coming from an
// IDE already has in their fingers.
//
// Cyrillic is ordinary text here: the buffer is a QString by the time it gets
// this far (cp1251 files are decoded on load), so isUpper/isLower answer for
// `МойТекст` exactly as they do for `MyText`.
namespace aoui::app::camel {

// The five things a character can be as far as humps are concerned. Digits
// count as lower: `v2Name` has its hump at the N, not at the 2.
enum class Input : std::uint8_t { Upper, Lower, Underscore, Space, Other };

[[nodiscard]] inline Input inputOf(QChar c) {
    if (c.isUpper())
        return Input::Upper;
    if (c.isLower() || c.isDigit())
        return Input::Lower;
    if (c == u'_')
        return Input::Underscore;
    if (c.isSpace() && c != QChar::ParagraphSeparator)
        return Input::Space;
    return Input::Other;
}

namespace detail {

[[nodiscard]] inline Input at(QStringView text, int i) {
    return i >= 0 && i < static_cast<int>(text.size()) ? inputOf(text.at(i)) : Input::Other;
}

// What the machine falls back to on punctuation: the plain word step, so that
// `)` or `,` is skipped in one press instead of one character at a time.
[[nodiscard]] inline int wordRight(QStringView text, int from) {
    const auto len = static_cast<int>(text.size());
    int i = from;
    while (i < len && at(text, i) == Input::Other)
        ++i;
    while (i < len && at(text, i) == Input::Space)
        ++i;
    return i;
}

[[nodiscard]] inline int wordLeft(QStringView text, int from) {
    int i = from;
    while (i > 0 && at(text, i - 1) == Input::Space)
        --i;
    if (i > 0 && at(text, i - 1) == Input::Other) {
        while (i > 0 && at(text, i - 1) == Input::Other)
            --i;
        return i;
    }
    while (i > 0 && at(text, i - 1) != Input::Space && at(text, i - 1) != Input::Other)
        --i;
    return i;
}

} // namespace detail

// The next stop strictly right of `from`, or text.size() at the end. Stops
// before an upper that starts a hump, after a run of underscores, and where a
// run of upper-case gives way to lower (`HTMLParser` stops at the P).
[[nodiscard]] inline int nextHump(QStringView text, int from) {
    const auto len = static_cast<int>(text.size());
    int i = from < 0 ? 0 : from;
    // 0 start, 1 inside lower, 2 inside an upper RUN, 4 one upper seen,
    // 6 inside underscores, 7 inside spaces -- the numbers are Qt Creator's.
    int state = 0;
    for (;;) {
        if (i >= len)
            return len;
        const Input in = detail::at(text, i);
        switch (state) {
        case 0:
            switch (in) {
            case Input::Upper:
                state = 4;
                break;
            case Input::Lower:
                state = 1;
                break;
            case Input::Underscore:
                state = 6;
                break;
            default:
                return detail::wordRight(text, i);
            }
            break;
        case 1:
            switch (in) {
            case Input::Upper:
                return i;
            case Input::Lower:
                break;
            case Input::Underscore:
                state = 6;
                break;
            case Input::Space:
                state = 7;
                break;
            default:
                return i;
            }
            break;
        case 2:
            switch (in) {
            case Input::Upper:
                break;
            case Input::Lower:
                return i - 1; // the last upper belongs to the lower word
            case Input::Underscore:
                state = 6;
                break;
            case Input::Space:
                state = 7;
                break;
            default:
                return i;
            }
            break;
        case 4:
            switch (in) {
            case Input::Upper:
                state = 2;
                break;
            case Input::Lower:
                state = 1;
                break;
            case Input::Underscore:
                state = 6;
                break;
            case Input::Space:
                state = 7;
                break;
            default:
                return i;
            }
            break;
        case 6:
            switch (in) {
            case Input::Underscore:
                break;
            case Input::Space:
                state = 7;
                break;
            default:
                return i;
            }
            break;
        default: // 7
            if (in != Input::Space)
                return i;
            break;
        }
        ++i;
    }
}

// The mirror image: the next stop strictly left of `from`, or 0 at the start.
[[nodiscard]] inline int prevHump(QStringView text, int from) {
    int i = (from > static_cast<int>(text.size()) ? static_cast<int>(text.size()) : from) - 1;
    if (i < 0)
        return 0;
    // 0 start, 1 inside an upper run, 2 inside lower, 3 underscores, 4 spaces.
    int state = 0;
    for (;;) {
        const Input in = detail::at(text, i);
        switch (state) {
        case 0:
            switch (in) {
            case Input::Upper:
                state = 1;
                break;
            case Input::Lower:
                state = 2;
                break;
            case Input::Underscore:
                state = 3;
                break;
            case Input::Space:
                state = 4;
                break;
            default:
                return detail::wordLeft(text, i + 1);
            }
            break;
        case 1:
            if (in != Input::Upper)
                return i + 1;
            break;
        case 2:
            switch (in) {
            case Input::Upper:
                return i; // the upper opens the word we walked
            case Input::Lower:
                break;
            default:
                return i + 1;
            }
            break;
        case 3:
            switch (in) {
            case Input::Underscore:
                break;
            case Input::Upper:
                state = 1;
                break;
            case Input::Lower:
                state = 2;
                break;
            default:
                return i + 1;
            }
            break;
        default: // 4
            switch (in) {
            case Input::Space:
                break;
            case Input::Upper:
                state = 1;
                break;
            case Input::Lower:
                state = 2;
                break;
            case Input::Underscore:
                state = 3;
                break;
            default:
                return i + 1;
            }
            break;
        }
        if (--i < 0)
            return 0;
    }
}

} // namespace aoui::app::camel
