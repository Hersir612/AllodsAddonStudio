#pragma once

#include <algorithm>
#include <optional>
#include <vector>

#include <QChar>
#include <QString>
#include <QStringView>

// One class of authored damage, repaired the way the client reads it.
//
// StatManager ships `<Name>BuildNameEdit</Text>` -- a closing tag whose name
// matches nothing that is open -- and the client still reads the name (the
// addon works in the game). QDomDocument refuses the whole file, which turned
// one sloppy line into "no child named 'BuildNameEdit'" at run time.
//
// The repair is deliberately narrow: a closer whose name is open NOWHERE on
// the stack is a typo for the innermost element and is respelled to close it.
// A closer that names something DEEPER on the stack is crossed markup -- an
// ordering problem, not a spelling one -- and is left alone, so a genuinely
// broken file still fails the reparse and reports a parse error. Nothing is
// ever appended: a truncated file stays truncated.
namespace aoui::io {

namespace detail {

[[nodiscard]] inline bool nameChar(QChar c) {
    return c.isLetterOrNumber() || c == u'_' || c == u'-' || c == u'.' || c == u':';
}

// The end of a skippable section that started at `from`, or -1.
[[nodiscard]] inline qsizetype skipSpecial(QStringView xml, qsizetype from) {
    const auto ends = [&xml, from](QStringView opener, QStringView closer) -> qsizetype {
        if (!xml.mid(from).startsWith(opener))
            return -1;
        const qsizetype end = xml.indexOf(closer, from + opener.size());
        return end < 0 ? xml.size() : end + closer.size();
    };
    if (const qsizetype end = ends(u"<!--", u"-->"); end >= 0)
        return end;
    if (const qsizetype end = ends(u"<![CDATA[", u"]]>"); end >= 0)
        return end;
    if (const qsizetype end = ends(u"<?", u"?>"); end >= 0)
        return end;
    if (const qsizetype end = ends(u"<!", u">"); end >= 0)
        return end;
    return -1;
}

} // namespace detail

[[nodiscard]] inline std::optional<QString> repairMismatchedClosers(const QString& xml) {
    QString out;
    out.reserve(xml.size());
    std::vector<QString> open;
    bool repaired = false;
    qsizetype at = 0;
    const QStringView view{xml};
    while (at < view.size()) {
        const qsizetype lt = view.indexOf(u'<', at);
        if (lt < 0) {
            out += view.mid(at);
            break;
        }
        out += view.mid(at, lt - at);
        if (const qsizetype end = detail::skipSpecial(view, lt); end >= 0) {
            out += view.mid(lt, end - lt);
            at = end;
            continue;
        }
        if (lt + 1 < view.size() && view.at(lt + 1) == u'/') { // a closer
            qsizetype nameEnd = lt + 2;
            while (nameEnd < view.size() && detail::nameChar(view.at(nameEnd)))
                ++nameEnd;
            const qsizetype gt = view.indexOf(u'>', nameEnd);
            if (gt < 0) { // truncated mid-tag: nothing to respell
                out += view.mid(lt);
                break;
            }
            const QString name = view.mid(lt + 2, nameEnd - lt - 2).toString();
            if (open.empty())
                return std::nullopt; // a closer with nothing open: not a spelling problem
            if (name == open.back() || std::ranges::contains(open, name)) {
                // Well formed, or crossed. Either way it is not ours to touch;
                // crossed markup fails the reparse and reports honestly.
                out += view.mid(lt, gt + 1 - lt);
                if (name == open.back())
                    open.pop_back();
            } else {
                out += QStringLiteral("</") + open.back() + QStringLiteral(">");
                open.pop_back();
                repaired = true;
            }
            at = gt + 1;
            continue;
        }
        // An opener. Copy it whole, honouring quoted attribute values.
        qsizetype nameEnd = lt + 1;
        while (nameEnd < view.size() && detail::nameChar(view.at(nameEnd)))
            ++nameEnd;
        const QString name = view.mid(lt + 1, nameEnd - lt - 1).toString();
        qsizetype scan = nameEnd;
        QChar quote{};
        bool selfClosing = false;
        while (scan < view.size()) {
            const QChar c = view.at(scan);
            if (!quote.isNull()) {
                if (c == quote)
                    quote = QChar{};
            } else if (c == u'"' || c == u'\'') {
                quote = c;
            } else if (c == u'>') {
                selfClosing = scan > lt && view.at(scan - 1) == u'/';
                ++scan;
                break;
            }
            ++scan;
        }
        out += view.mid(lt, scan - lt);
        if (!name.isEmpty() && !selfClosing && scan <= view.size() &&
            (scan == 0 || view.at(scan - 1) == u'>'))
            open.push_back(name);
        at = scan;
    }
    return repaired ? std::optional<QString>{out} : std::nullopt;
}

} // namespace aoui::io
