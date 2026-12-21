#pragma once

#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

#include <QList>
#include <QString>
#include <QStringList>
#include <QStringView>

#include "model/widget.h"
#include "render/container_arrange.h"
#include "render/text_line.h"

// What a running addon has written into its text widgets: SetVal( tag, value )
// per widget and the lines a text container has been pushed.
//
// It lives beside the graph rather than in it, because the model is the XDB
// document: a tagged value there is {Tag, TagValueFileRef}, a pointer to a file
// on disk, with nowhere to put a string a script made up at runtime. Keeping
// them here also means a run cannot dirty the document by writing text.
namespace aoui::emu {

class TextValues {
public:
    void set(const model::Widget& widget, const QString& tag, QString value,
             const QString& markup = {}) {
        tags_[&widget][tag] = std::move(value);
        if (!markup.isNull())
            markup_[&widget].insert_or_assign(tag, markup);
        else if (const auto it = markup_.find(&widget); it != markup_.end())
            it->second.erase(tag);
    }

    [[nodiscard]] std::map<QString, QString> markupOf(const model::Widget& widget) const {
        if (const auto it = markup_.find(&widget); it != markup_.end())
            return it->second;
        return {};
    }

    // Plain text belongs to the format. ClearValues removes substitutions only.
    void setPlain(const model::Widget& widget, const std::optional<QString>& text) {
        if (text)
            plain_.insert_or_assign(&widget, *text);
        else
            plain_.erase(&widget);
    }

    [[nodiscard]] std::optional<QString> plainOf(const model::Widget& widget) const {
        if (const auto it = plain_.find(&widget); it != plain_.end())
            return it->second;
        return std::nullopt;
    }

    void clear(const model::Widget& widget) {
        tags_.erase(&widget);
        markup_.erase(&widget);
        lines_.erase(&widget);
    }

    // A container's lines, oldest first -- the chat/log idiom (PushBackText,
    // PopFront when the element limit is reached).
    void pushBack(const model::Widget& widget, render::TextLine line) {
        auto& lines = lines_[&widget];
        const int limit = render::elementLimit(widget);
        lines.append(std::move(line));
        if (limit > 0 && lines.size() > limit && render::rotates(widget))
            lines.removeFirst();
    }
    // The other end of the chat/log idiom: a line put at the TOP, which is how
    // a newest-first log is written. Symmetrical with pushBack rather than a
    // reversed traversal, because the container draws them in list order.
    void pushFront(const model::Widget& widget, render::TextLine line) {
        auto& lines = lines_[&widget];
        const int limit = render::elementLimit(widget);
        lines.prepend(std::move(line));
        if (limit > 0 && lines.size() > limit && render::rotates(widget))
            lines.removeLast();
    }

    // One line taken out by its place, which RemoveAt names. Out of range is a
    // no-op rather than a raise: the client drops it too.
    void removeAt(const model::Widget& widget, int index) {
        const auto it = lines_.find(&widget);
        if (it == lines_.end() || index < 0 || index >= it->second.size())
            return;
        it->second.removeAt(index);
    }

    void popFront(const model::Widget& widget) {
        if (const auto it = lines_.find(&widget);
            it != lines_.end() && !it->second.isEmpty())
            it->second.removeFirst();
    }
    void popBack(const model::Widget& widget) {
        if (const auto it = lines_.find(&widget);
            it != lines_.end() && !it->second.isEmpty())
            it->second.removeLast();
    }
    // RemoveItems: every element leaves, and nothing else does. A text
    // container's tagged values are not its elements -- its format file is
    // still whatever the descriptor said -- so this is not `clear`.
    // InsertText( position, text ) -- "счет начинается с нуля". A position past
    // the end appends rather than being refused: the client's own example
    // computes one from a count, and a container that dropped the line would
    // lose text nobody could tell was lost.
    void insertLine(const model::Widget& widget, int position, render::TextLine line) {
        auto& lines = lines_[&widget];
        lines.insert(std::clamp(position, 0, static_cast<int>(lines.size())), std::move(line));
    }

    void clearLines(const model::Widget& widget) { lines_.erase(&widget); }

    [[nodiscard]] int lineCount(const model::Widget& widget) const {
        const auto it = lines_.find(&widget);
        return it == lines_.end() ? 0 : static_cast<int>(it->second.size());
    }

    [[nodiscard]] std::span<const render::TextLine> linesOf(const model::Widget& widget) const {
        if (const auto it = lines_.find(&widget); it != lines_.end())
            return it->second;
        return {};
    }

    // Plain text for scripts and inspectors. The renderer uses linesOf to keep
    // styles and element boundaries, including embedded newlines.
    [[nodiscard]] std::optional<QString> value(const model::Widget& widget,
                                               QStringView tag) const {
        if (const auto byWidget = tags_.find(&widget); byWidget != tags_.end())
            if (const auto byTag = byWidget->second.find(tag.toString());
                byTag != byWidget->second.end())
                return byTag->second;
        if (const auto lines = lines_.find(&widget); lines != lines_.end()) {
            QStringList labels;
            for (const auto& line : lines->second)
                labels << line.text;
            return labels.join(u'\n');
        }
        return std::nullopt;
    }

    // Every tag a run has written on this widget, for TextViewSafe:GetValuedText
    // -- which hands back the markup AND the values filled into it.
    [[nodiscard]] std::map<QString, QString> tagsOf(const model::Widget& widget) const {
        const auto it = tags_.find(&widget);
        if (it == tags_.end())
            return {};
        // Ordered on the way out: a ValuedText handed back has to compare equal
        // to one built the same way, and an unordered map cannot promise that.
        return {it->second.begin(), it->second.end()};
    }

    // How many widgets a run has written text into, and how many values in
    // total. It is the cheapest honest measure of "did the addon react": a
    // damage meter that counted nothing and a battle text that printed nothing
    // both leave this at zero, whatever else the run reports.
    [[nodiscard]] int widgetsWritten() const {
        return static_cast<int>(tags_.size() + lines_.size());
    }
    [[nodiscard]] int valuesWritten() const { return static_cast<int>(written().size()); }

    // Everything a run has written, in no particular order. For a test that
    // wants to know WHAT an addon put on screen rather than how much.
    [[nodiscard]] QStringList written() const {
        QStringList out;
        for (const auto& [widget, byTag] : tags_)
            for (const auto& [tag, value] : byTag)
                out << value;
        for (const auto& [widget, lines] : lines_)
            for (const auto& line : lines)
                out << line.text;
        return out;
    }

private:
    std::unordered_map<const model::Widget*, std::unordered_map<QString, QString>> tags_;
    std::unordered_map<const model::Widget*, std::map<QString, QString>> markup_;
    std::unordered_map<const model::Widget*, QString> plain_;
    std::unordered_map<const model::Widget*, QList<render::TextLine>> lines_;
};

} // namespace aoui::emu
