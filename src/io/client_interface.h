#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include <QString>
#include <QStringList>

class QThread;

namespace aoui::model {
class UITexture;
class Widget;
} // namespace aoui::model

namespace aoui::io {

enum class StockUiSource : std::uint8_t { Auto, Client, Map };

// Read-only descriptors from the installed client. A run instantiates its own
// widgets from them. Runs on the same thread can share the resource store.
class ClientInterface final {
    struct Data;

public:
    struct ActionBinding {
        QString name{};
        QStringList keys{};
    };

    [[nodiscard]] static std::expected<std::shared_ptr<ClientInterface>, QString>
    open(const std::filesystem::path& gameRoot);

    // Prepare on a worker and hand the mapped files to the consuming thread.
    using Result = std::expected<std::shared_ptr<ClientInterface>, QString>;
    [[nodiscard]] static Result prepare(const std::filesystem::path& root, QThread* target);
    class PreparedScope;

    [[nodiscard]] static std::span<const std::string_view> gameplayForms();
    [[nodiscard]] model::Widget* form(std::string_view name, QString* failure = nullptr);
    [[nodiscard]] model::Widget* relatedWidget(std::string_view addon, std::string_view name);
    [[nodiscard]] const model::UITexture* relatedTexture(std::string_view addon, std::string_view name,
                                                         std::string_view group = {});
    [[nodiscard]] std::optional<ActionBinding> classBinding(int slot) const;
    [[nodiscard]] static std::string_view classAddon(QStringView name);
    [[nodiscard]] static std::span<const std::string_view> classAddons();
    [[nodiscard]] QString relatedText(std::string_view addon, std::string_view group,
                                      std::string_view name) const;
    [[nodiscard]] std::optional<ActionBinding> actionBinding(int slot) const;
    [[nodiscard]] std::optional<ActionBinding> contextBinding(int slot) const;
    [[nodiscard]] const model::UITexture* iconTexture(std::string_view href);
    [[nodiscard]] const model::UITexture* mapTexture(std::string_view name);
    [[nodiscard]] const QString& fingerprint() const;

    // Older journals only cover the databases, texts and Interface.Mini.pak.
    [[nodiscard]] const QString& journalFingerprint() const;

    ~ClientInterface();
    ClientInterface(const ClientInterface&) = delete("parsed resources have one owner");
    ClientInterface& operator=(const ClientInterface&) = delete("parsed resources have one owner");
    ClientInterface(ClientInterface&&) = delete("a run borrows the resource store at a stable address");
    ClientInterface& operator=(ClientInterface&&) = delete("a run borrows the resource store at a stable address");

private:
    [[nodiscard]] std::optional<ActionBinding> missionBinding(std::string_view name) const;
    explicit ClientInterface(std::unique_ptr<Data> data);
    std::unique_ptr<Data> data_;
};

class ClientInterface::PreparedScope {
public:
    PreparedScope(std::filesystem::path root, Result result);
    ~PreparedScope();
    PreparedScope(const PreparedScope&) =
        delete ("the scope restores the previous client exactly once");
    PreparedScope& operator=(const PreparedScope&) =
        delete ("the scope restores the previous client exactly once");
    PreparedScope(PreparedScope&&) = delete ("the calling thread holds the scope's address");
    PreparedScope&
    operator=(PreparedScope&&) = delete ("the calling thread holds the scope's address");

private:
    friend class ClientInterface;
    std::filesystem::path root_;
    Result result_;
    const PreparedScope* previous_;
};

} // namespace aoui::io
