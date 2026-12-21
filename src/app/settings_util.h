#pragma once

#include <concepts>

#include <QSettings>
#include <QString>
#include <QVariant>

// Settings hygiene (Qt Creator's QtcSettings::setValueWithDefault): a value
// equal to its default is REMOVED instead of written, so the settings file
// stays minimal and a later change of the default reaches every user who
// never overrode it.
namespace aoui::app {

// T.10: what a setting's value has to be -- comparable with its default (that
// comparison IS the function) and copyable into a QVariant. The negative
// assert is the proof that the concept cuts.
template <typename T>
concept SettingValue = std::equality_comparable<T> && std::copy_constructible<T>;

namespace detail {
struct NotComparable {};
} // namespace detail
static_assert(SettingValue<int> && SettingValue<QString>);
static_assert(!SettingValue<detail::NotComparable>,
              "a value that cannot be compared with its default cannot be a setting");

template <SettingValue T>
inline void setValueWithDefault(QSettings& settings, const QString& key, const T& value,
                                const T& defaultValue) {
    if (value == defaultValue)
        settings.remove(key);
    else
        settings.setValue(key, QVariant::fromValue(value));
}

} // namespace aoui::app
