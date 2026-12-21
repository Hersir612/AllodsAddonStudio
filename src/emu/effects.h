#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <QString>

#include "emu/transforms.h"
#include "emu/widget_registry.h"
#include "model/widget.h"

// Widget effects, on the virtual clock.
//
// The client animates a widget's opacity, position and size from script
// (PlayFadeEffect, PlayMoveEffectSequence and friends), and addons lean on it
// for anything that changes by itself: the official ZoneAnnounce sample fades
// its message in and out, and every bar in ModernUI -- health, mana, cast --
// fills by resizing itself. Running those on the emulator's own clock rather
// than skipping to the end is what makes such an addon watchable: skipping
// would leave the message at opacity 0 and the bar at its final width, neither
// of which is what the player sees.
//
// Rotation and text scale live beside the graph (see Transforms): remembered,
// read back honestly, and finished on the virtual clock with the event the
// addon is waiting for -- a run that never finished a rotation left
// ModernUI's cast icon spinning forever. The canvas draws both.
namespace aoui::emu {

// The effect types the emulator runs, named as the client names them (ET_*).
// One of each may be active per widget at a time; a new one interrupts the old,
// which is the documented behaviour and the reason the map is keyed by both.
enum class EffectKind : std::uint8_t { Fade, Move, Resize, Rotation, TextScale };

// The individual numbers an effect animates. ET_MOVE covers posX/posY and the
// highPos pair, ET_RESIZE sizeX/sizeY, ET_FADE the opacity -- straight from the
// documented effect types.
enum class EffectChannel : std::uint8_t {
    Fade,
    PosX,
    PosY,
    HighPosX,
    HighPosY,
    SizeX,
    SizeY,
    // ET_TEXTURE_ROTATION and ET_TEXT_SCALE: one number each, kept beside the
    // graph rather than in it (see Transforms).
    Rotation,
    TextScale,
};
inline constexpr std::size_t kEffectChannelCount = 9;

// Every kind, for the calls that are about all of them: FinishAllEffects, a
// destroyed widget's cancel, "is anything running here". A list of three used
// to stand in for this, so a rotation or a text-scale effect survived both
// FinishAllEffects and DestroyWidget.
inline constexpr std::array kAllEffectKinds{EffectKind::Fade, EffectKind::Move,
                                            EffectKind::Resize, EffectKind::Rotation,
                                            EffectKind::TextScale};

// How a leg moves from its start to its finish -- the EA_* list: "равномерное
// изменение параметра", "изменение параметра с последующим восстановлением",
// "ускоренное изменение параметра".
enum class EffectAlgorithm : std::uint8_t { Monotonous, SymmetricFlash, Accelerated };

// How far along a leg's value is, 0 (start) to 1 (finish), at `progress`
// through its time. A flash goes out and comes back, so it ENDS where it
// started; acceleration is read as starting from rest, the square of the time.
[[nodiscard]] constexpr float easedProgress(EffectAlgorithm algorithm, float progress) {
    switch (algorithm) {
        case EffectAlgorithm::Monotonous: return progress;
        case EffectAlgorithm::Accelerated: return progress * progress;
        case EffectAlgorithm::SymmetricFlash:
            return progress < 0.5F ? 2.0F * progress : 2.0F * (1.0F - progress);
    }
    return progress;
}

// One leg of a sequence. A channel with no `to` is not animated by this leg;
// missing values are filled in at play time from the previous leg, or from the
// widget itself, exactly as the docs describe ("в этом случае недостающие
// данные будут взяты из текущего состояния виджета").
struct EffectStep {
    struct Channel {
        std::optional<float> from;
        std::optional<float> to;
    };

    std::array<Channel, kEffectChannelCount> channels{};
    std::int64_t durationMs = 0;
    EffectAlgorithm algorithm = EffectAlgorithm::Monotonous;

    [[nodiscard]] Channel& at(EffectChannel channel) {
        return channels.at(static_cast<std::size_t>(channel));
    }
    [[nodiscard]] const Channel& at(EffectChannel channel) const {
        return channels.at(static_cast<std::size_t>(channel));
    }
};

class EffectRunner {
public:
    EffectRunner(WidgetRegistry& registry, Transforms& transforms)
        : registry_(&registry), transforms_(&transforms) {}

    // A run has exactly one of these: a copy would animate the same widgets
    // from two schedules, and a move would strand the schedules mid-play.
    EffectRunner(const EffectRunner&) = delete("an effect runner belongs to one run");
    EffectRunner& operator=(const EffectRunner&) = delete("an effect runner belongs to one run");
    EffectRunner(EffectRunner&&) = delete("an effect runner belongs to one run");
    EffectRunner& operator=(EffectRunner&&) = delete("an effect runner belongs to one run");
    ~EffectRunner() = default;

    // What the sequence table's showOnStart / hideOnFinish flags ask for.
    enum class ShowOnStart : std::uint8_t { No, Yes };
    enum class HideOnFinish : std::uint8_t { No, Yes };
    // Whether an event is wanted: needEvent for a single effect, sendFinishEvent
    // and sendStepEvent for a sequence. Default false in the client, and it
    // matters: ModernUI hides its buff tooltip from the finish, and
    // UniverseMeter's whole timer is a cycled sequence's step events.
    enum class NeedEvent : std::uint8_t { No, Yes };
    // A single effect (Play*Effect) announces EVENT_EFFECT_FINISHED; a sequence
    // (Play*EffectSequence) speaks in EVENT_EFFECT_SEQUENCE_FINISHED / _STEP.
    enum class Form : std::uint8_t { Single, Sequence };
    enum class Cycled : std::uint8_t { No, Yes };

    struct PlayOptions {
        Form form = Form::Single;
        ShowOnStart show = ShowOnStart::No;
        HideOnFinish hide = HideOnFinish::No;
        NeedEvent finishEvent = NeedEvent::No; // needEvent / sendFinishEvent
        NeedEvent stepEvents = NeedEvent::No;  // sendStepEvent
        // "Зацикленная цепочка эффектов будет исполняться до явного прерывания."
        Cycled cycled = Cycled::No;
        // "eventLabel ... при наличии будет присылаться в событиях шага /
        // окончания цепочки, приводится к строке".
        std::optional<QString> label{};
        // "С какой миллисекунды начать цепочку эффектов (может быть больше
        // длительности цепочки, тогда start = start % duration)".
        std::int64_t startOffsetMs = 0;
    };

    // One thing an effect has to say: which event, about whom, and for a
    // step, which one ("номер завершенного шага цепочки (соответствует
    // индексу описателя шага)", counted from 1 as the table is).
    enum class Announcement : std::uint8_t { Finished, SequenceFinished, SequenceStep };
    struct Notice {
        model::Widget* widget = nullptr;
        EffectKind kind = EffectKind::Fade;
        Announcement what = Announcement::Finished;
        int step = 0;
        std::optional<QString> label{};
    };
    // FinishEffect's first argument: "выставить состояние виджета как конечное
    // (true) или оставить виджет в том состоянии в котором он находится в
    // момент прерывания (false). По умолчанию false."
    enum class FinalPosition : std::uint8_t { LeaveWhereItIs, JumpToEnd };
    // Its second: send the event whether or not the play asked for one.
    enum class SendEvent : std::uint8_t { No, Yes };

    // Starts (or replaces) `widget`'s sequence of this kind and applies its
    // first values immediately, so the frame the script started it on already
    // looks right.
    void play(model::Widget& widget, EffectKind kind, std::vector<EffectStep> steps,
              PlayOptions options);

    // Stops one effect. `final` decides whether the widget lands on the
    // sequence's end or stays where the interruption caught it.
    void finish(model::Widget& widget, EffectKind kind, FinalPosition final, SendEvent send);
    // FinishAllEffects: every kind currently running on the widget.
    void finishAll(model::Widget& widget, FinalPosition final, SendEvent send);

    // Drops every effect on the widget without touching it -- for a widget a
    // script destroyed mid-animation.
    void cancel(const model::Widget& widget);

    // Advances every running sequence by `elapsedMs` of virtual time.
    void step(std::int64_t elapsedMs);

    [[nodiscard]] bool isPlaying(const model::Widget& widget) const;
    [[nodiscard]] bool isPlaying(const model::Widget& widget, EffectKind kind) const {
        return sequences_.contains(std::pair{&widget, kind});
    }
    // GetActiveEffectRemainingMs covers only the current step of the requested effect.
    [[nodiscard]] std::int64_t remainingMs(const model::Widget& widget, EffectKind kind) const;

    // Called for everything an effect has to say that a script asked to hear.
    // The runner has no VM of its own; the runtime installs this and turns a
    // notice into the event its Announcement names.
    void setNotifier(std::function<void(const Notice&)> notifier) {
        notify_ = std::move(notifier);
    }

private:
    struct Sequence {
        model::Widget* widget = nullptr;
        EffectKind kind = EffectKind::Fade;
        std::vector<EffectStep> steps;
        std::size_t current = 0;
        std::int64_t elapsedInStep = 0;
        PlayOptions options;
        // Which play this is. A handler told about a step may start a new
        // effect of the same kind on the same widget; the ending collected for
        // the old one must not land on the new one.
        std::uint64_t serial = 0;
    };

    // Moves a sequence `elapsedMs` along its legs, wrapping a cycled one, and
    // collects the step notices it asked for. False once it has run out.
    [[nodiscard]] bool advance(Sequence& sequence, std::int64_t elapsedMs,
                               std::vector<Notice>& notices) const;
    // Writes the widget where the sequence's current leg has it now.
    void applyCurrent(const Sequence& sequence);
    void tell(const Notice& notice) const {
        if (notify_)
            notify_(notice);
    }

    // Writes one channel's value into the widget, or -- for the two that the
    // document has no field for -- into the run's transform store. Returns
    // whether anything changed, so a still frame does not ask for a redraw.
    [[nodiscard]] bool applyChannel(model::Widget& widget, EffectChannel channel, float value);
    // Applies every channel this step animates, at `progress` through it.
    void applyStep(model::Widget& widget, const EffectStep& step, float progress);

    // Keyed by widget AND kind, because a move and a fade run side by side --
    // and ordered rather than hashed, so a run's effects are applied in the
    // same order every time. Replay leans on that.
    std::map<std::pair<const model::Widget*, EffectKind>, Sequence> sequences_;
    std::uint64_t plays_ = 0;
    std::function<void(const Notice&)> notify_;
    WidgetRegistry* registry_;
    Transforms* transforms_;
};

} // namespace aoui::emu
