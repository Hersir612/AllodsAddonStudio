#pragma once

#include <functional>
#include <vector>

#include <QString>

// A tiny variable-expansion registry (Qt Creator's MacroExpander concept):
// %{Name} placeholders with descriptions and live value providers. The
// window registers the addon-scoped set once; external tools (and any future
// free-form field) expand through it, and the settings page lists it in a
// chooser popup for discoverability.
namespace aoui::app {

class MacroExpander {
public:
    struct Variable {
        QString name;        // spelled without the %{} wrapper
        QString description; // one line, shown in the chooser
        std::function<QString()> value;
    };

    void registerVariable(QString name, QString description,
                          std::function<QString()> value) {
        m_variables.push_back({.name = std::move(name),
                               .description = std::move(description),
                               .value = std::move(value)});
    }

    [[nodiscard]] const std::vector<Variable>& variables() const { return m_variables; }

    [[nodiscard]] QString expand(QString text) const {
        for (const Variable& v : m_variables) {
            const QString token = QStringLiteral("%{") + v.name + QLatin1Char('}');
            if (text.contains(token))
                text.replace(token, v.value ? v.value() : QString());
        }
        return text;
    }

private:
    std::vector<Variable> m_variables;
};

} // namespace aoui::app
