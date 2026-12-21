#include "emu/effects.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "emu/indexing.h"
#include "model/widget.h"
#include "emu/transforms.h"

namespace aoui::emu {
namespace {

// The widget's current value for a channel: what a play with no `start` (or a
// partial one) fills the gap with.
[[nodiscard]] float currentValue(const model::Widget& widget, const Transforms& transforms,
                                 EffectChannel channel) {
    switch (channel) {
        case EffectChannel::Fade: return widget.fade.value_or(1.0F);
        case EffectChannel::PosX: return widget.Placement.X.Pos.value_or(0.0F);
        case EffectChannel::PosY: return widget.Placement.Y.Pos.value_or(0.0F);
        case EffectChannel::HighPosX: return widget.Placement.X.HighPos.value_or(0.0F);
        case EffectChannel::HighPosY: return widget.Placement.Y.HighPos.value_or(0.0F);
        case EffectChannel::SizeX: return widget.Placement.X.Size.value_or(0.0F);
        case EffectChannel::SizeY: return widget.Placement.Y.Size.value_or(0.0F);
        // ET_TEXTURE_ROTATION / ET_TEXT_SCALE live beside the graph, not in it
        // (see Transforms): "where the widget is now" is the store's answer.
        // The scale's resting value is 1.0 -- a start filled with 0 would grow
        // every text from nothing instead of from its current size.
        case EffectChannel::Rotation: return transforms.rotation(widget);
        case EffectChannel::TextScale: return transforms.textScale(widget);
    }
    return 0.0F;
}

[[nodiscard]] std::int64_t totalDurationMs(const std::vector<EffectStep>& steps) {
    std::int64_t total = 0;
    for (const EffectStep& leg : steps)
        total += leg.durationMs; // each is clamped to a day where it is read
    return total;
}

} // namespace

void EffectRunner::play(model::Widget& widget, EffectKind kind, std::vector<EffectStep> steps,
                        PlayOptions options) {
    if (steps.empty()) {
        sequences_.erase(std::pair{&widget, kind});
        return;
    }
    if (options.show == ShowOnStart::Yes)
        widget.Visible = true;

    // Fill in what the script left out, in the order the docs prescribe: a
    // missing start comes from where the widget is now (or from where the
    // previous leg ended), and a missing finish from the start.
    std::array<float, kEffectChannelCount> previous{};
    std::array<bool, kEffectChannelCount> seen{};
    for (EffectStep& step : steps) {
        for (std::size_t i = 0; i < kEffectChannelCount; ++i) {
            EffectStep::Channel& channel = step.channels.at(i);
            if (!channel.from.has_value() && !channel.to.has_value())
                continue;
            const auto which = static_cast<EffectChannel>(i);
            if (!channel.from.has_value())
                channel.from =
                    seen.at(i) ? previous.at(i) : currentValue(widget, *transforms_, which);
            if (!channel.to.has_value())
                channel.to = channel.from;
            // Where the leg LEAVES the widget: a flash comes back to its start.
            previous.at(i) =
                step.algorithm == EffectAlgorithm::SymmetricFlash ? *channel.from : *channel.to;
            seen.at(i) = true;
        }
    }

    Sequence sequence{.widget = &widget,
                      .kind = kind,
                      .steps = std::move(steps),
                      .current = 0,
                      .elapsedInStep = 0,
                      .options = std::move(options),
                      .serial = ++plays_};
    // Started part-way in: positioned there without announcing the legs the
    // offset skipped -- they were never played, only jumped over.
    if (const std::int64_t total = totalDurationMs(sequence.steps);
        sequence.options.startOffsetMs > 0 && total > 0) {
        std::vector<Notice> skipped;
        static_cast<void>(advance(sequence, sequence.options.startOffsetMs % total, skipped));
    }
    const Sequence& placed =
        sequences_.insert_or_assign(std::pair{&widget, kind}, std::move(sequence)).first->second;
    applyCurrent(placed);
}

void EffectRunner::applyCurrent(const Sequence& sequence) {
    const EffectStep* const current = atOrNull(sequence.steps, sequence.current);
    if (current == nullptr)
        return;
    // A leg that lasts nothing is only ever stood on before it is passed (the
    // next step moves past it), so it shows its start, as a fresh play does.
    const float progress = current->durationMs > 0
                               ? static_cast<float>(sequence.elapsedInStep) /
                                     static_cast<float>(current->durationMs)
                               : 0.0F;
    applyStep(*sequence.widget, *current, progress);
}

bool EffectRunner::advance(Sequence& sequence, std::int64_t elapsedMs,
                           std::vector<Notice>& notices) const {
    // A chain of legs that all last nothing cannot go round: it would spin here
    // forever. The client asks for strictly positive durations; this is what
    // holds a script that did not give them.
    const bool cycles =
        sequence.options.cycled == Cycled::Yes && totalDurationMs(sequence.steps) > 0;
    std::int64_t left = elapsedMs;
    while (left > 0) {
        const EffectStep* const leg = atOrNull(sequence.steps, sequence.current);
        if (leg == nullptr)
            break;
        const std::int64_t remaining = leg->durationMs - sequence.elapsedInStep;
        if (left < remaining) {
            sequence.elapsedInStep += left;
            break;
        }
        // This leg is over: land exactly on its end and move on, so a long
        // step cannot skip a leg's endpoint.
        left -= std::max<std::int64_t>(remaining, 0);
        sequence.elapsedInStep = 0;
        const std::size_t done = sequence.current++;
        const bool last = sequence.current == sequence.steps.size();
        // "Посылать событие об окончании каждого промежуточного шага (но не
        // последнего)". A cycled chain has no last step -- it runs until it is
        // interrupted -- and UniverseMeter's whole timer is ONE cycled step
        // asking for step events, which works in the game.
        if (sequence.options.stepEvents == NeedEvent::Yes && (!last || cycles))
            notices.push_back(Notice{.widget = sequence.widget,
                                     .kind = sequence.kind,
                                     .what = Announcement::SequenceStep,
                                     .step = static_cast<int>(done) + 1,
                                     .label = sequence.options.label});
        if (last && cycles)
            sequence.current = 0;
    }
    return atOrNull(sequence.steps, sequence.current) != nullptr;
}

void EffectRunner::finish(model::Widget& widget, EffectKind kind, FinalPosition final,
                          SendEvent send) {
    const auto it = sequences_.find(std::pair{&widget, kind});
    if (it == sequences_.end()) {
        // FinishEffect on a widget with nothing running is a no-op, except that
        // an explicit sendEvent is still honoured -- the client's wording is
        // "вне зависимости от того было ли оно затребовано при старте".
        if (send == SendEvent::Yes)
            tell(Notice{.widget = &widget, .kind = kind});
        return;
    }
    const Sequence sequence = std::move(it->second);
    sequences_.erase(it);
    if (final == FinalPosition::JumpToEnd)
        applyStep(widget, sequence.steps.back(), 1.0F);
    if (sequence.options.hide == HideOnFinish::Yes)
        widget.Visible = false;
    // A sequence ends in the sequence's own event, carrying its label; a
    // single effect in EVENT_EFFECT_FINISHED. FinishEffect's sendEvent forces
    // whichever this one is.
    if (send == SendEvent::Yes || sequence.options.finishEvent == NeedEvent::Yes)
        tell(Notice{.widget = &widget,
                    .kind = kind,
                    .what = sequence.options.form == Form::Sequence
                                ? Announcement::SequenceFinished
                                : Announcement::Finished,
                    .label = sequence.options.label});
}

void EffectRunner::finishAll(model::Widget& widget, FinalPosition final, SendEvent send) {
    for (const EffectKind kind : kAllEffectKinds)
        if (isPlaying(widget, kind))
            finish(widget, kind, final, send);
}

void EffectRunner::cancel(const model::Widget& widget) {
    for (const EffectKind kind : kAllEffectKinds)
        sequences_.erase(std::pair{&widget, kind});
}

bool EffectRunner::isPlaying(const model::Widget& widget) const {
    return std::ranges::any_of(kAllEffectKinds,
                               [&](EffectKind kind) { return isPlaying(widget, kind); });
}

std::int64_t EffectRunner::remainingMs(const model::Widget& widget, EffectKind kind) const {
    const auto it = sequences_.find(std::pair{&widget, kind});
    if (it == sequences_.end())
        return 0;
    const auto& sequence = it->second;
    if (sequence.current >= sequence.steps.size())
        return 0;
    const auto duration = sequence.steps.at(sequence.current).durationMs;
    return std::max<std::int64_t>(0, duration - sequence.elapsedInStep);
}

void EffectRunner::step(std::int64_t elapsedMs) {
    // Sequences that end this step, and what the steps have to say, are
    // collected first: finishing one erases it, a handler may start or stop
    // others, and nobody's handler may see a half-updated map.
    struct Ended {
        model::Widget* widget = nullptr;
        EffectKind kind = EffectKind::Fade;
        std::uint64_t serial = 0;
    };
    std::vector<Ended> finished;
    std::vector<Notice> notices;
    for (auto& [key, sequence] : sequences_) {
        if (!advance(sequence, elapsedMs, notices)) {
            finished.push_back(
                Ended{.widget = sequence.widget, .kind = sequence.kind, .serial = sequence.serial});
            continue;
        }
        applyCurrent(sequence);
    }
    // The steps before the endings: a chain is told about its last step
    // (when it is told at all) before it is told it is over.
    for (const Notice& notice : notices)
        tell(notice);
    // A sequence that ran out lands on its end -- that is not an interruption,
    // it is the animation arriving. Only the play that ran out, though: a
    // handler above may have replaced it (or stopped it) already.
    for (const Ended& ended : finished) {
        const auto it = sequences_.find(std::pair{ended.widget, ended.kind});
        if (it != sequences_.end() && it->second.serial == ended.serial)
            finish(*ended.widget, ended.kind, FinalPosition::JumpToEnd, SendEvent::No);
    }
}

bool EffectRunner::applyChannel(model::Widget& widget, EffectChannel channel, float value) {
    const auto assign = [](std::optional<float>& field, float next) {
        if (field.has_value() && *field == next)
            return false;
        field = next;
        return true;
    };
    switch (channel) {
        case EffectChannel::Fade: {
            const float clamped = std::clamp(value, 0.0F, 1.0F);
            return assign(widget.fade, clamped);
        }
        case EffectChannel::PosX: return assign(widget.Placement.X.Pos, value);
        case EffectChannel::PosY: return assign(widget.Placement.Y.Pos, value);
        case EffectChannel::HighPosX: return assign(widget.Placement.X.HighPos, value);
        case EffectChannel::HighPosY: return assign(widget.Placement.Y.HighPos, value);
        case EffectChannel::SizeX: return assign(widget.Placement.X.Size, value);
        case EffectChannel::SizeY: return assign(widget.Placement.Y.Size, value);
        // Not fields of the document: the run's own transform store answers for
        // them, and the canvas reads them from there -- see Transforms.
        //
        // Both are guarded, because both come from a script and both are read
        // back: a NaN angle poisons every GetRotation an addon does arithmetic
        // on, and "коэффициент масштабирования >= 0.0" is the documented range.
        case EffectChannel::Rotation: {
            if (!std::isfinite(value) || transforms_->rotation(widget) == value)
                return false;
            transforms_->setRotation(widget, value);
            return true;
        }
        case EffectChannel::TextScale: {
            if (!std::isfinite(value))
                return false;
            const float scale = std::max(0.0F, value);
            if (transforms_->textScale(widget) == scale)
                return false;
            transforms_->setTextScale(widget, scale);
            return true;
        }
    }
    return false;
}

void EffectRunner::applyStep(model::Widget& widget, const EffectStep& step, float progress) {
    bool changed = false;
    for (std::size_t i = 0; i < kEffectChannelCount; ++i) {
        const EffectStep::Channel& channel = step.channels.at(i);
        if (!channel.from.has_value() || !channel.to.has_value())
            continue;
        const float value = *channel.from + (*channel.to - *channel.from) *
                                                easedProgress(step.algorithm, progress);
        changed = applyChannel(widget, static_cast<EffectChannel>(i), value) || changed;
    }
    if (changed)
        registry_->touch(); // the canvas redraws it where it now is
}

} // namespace aoui::emu
