#pragma once

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "config/config.hpp"

namespace mv
{
enum class SettingSource
{
    Default,
    File,
    Env
};

char const* settingSourceName(SettingSource source);

class ConfigStore
{
public:
    ConfigStore(std::map<std::string, std::string> env, std::optional<std::string> filePath);

    [[nodiscard]] Config effectiveConfig() const;
    [[nodiscard]] SettingSource sourceOf(std::string const& key) const;
    [[nodiscard]] std::optional<std::string> effectiveValue(std::string const& key) const;
    [[nodiscard]] bool hasFileLayer() const;
    [[nodiscard]] std::optional<std::string> filePath() const;
    // Without MV_CONFIG_FILE: the settings saved in the UI, in settings.json in the state directory. Versions up to
    // 1.5.0 saved to config.json and never read it at the start; such a file is put aside and does not count.
    // A saved value with which the configuration is not valid, or `check` throws, is ignored: a saved setting
    // must not keep the user from the UI that can repair it.
    void openSaved(std::string const& stateDir, std::function<void(Config const&)> const& check);
    struct Ignored
    {
        std::string value;
        std::string error;
    };
    [[nodiscard]] std::map<std::string, Ignored> ignored() const;
    // The names of the settings that come from the file.
    [[nodiscard]] std::vector<std::string> fromFile() const;
    // Whether the setting can be saved to the file: not when the environment sets it.
    [[nodiscard]] bool editable(std::string const& key) const;
    [[nodiscard]] std::string renderEnvBlock() const;
    // The layout the environment pins head `head` to at start (§6.1): MV_OUT<h>_LAYOUT, else
    // MV_ACTIVE_LAYOUT, when set in the environment (not the file).
    [[nodiscard]] std::optional<std::string> pinnedLayout(int head) const;

    struct UpdateResult
    {
        Config config;
        std::vector<std::string> changedKeys;
        std::vector<std::string> restartRequired;
    };

    std::variant<UpdateResult, std::string> update(std::map<std::string, std::optional<std::string>> const& changes);

private:
    void loadFile();
    // By its own name or its second one.
    [[nodiscard]] bool inEnvironment(std::string const& name) const;
    [[nodiscard]] std::map<std::string, std::string> mergedFile(std::map<std::string, std::optional<std::string>> const& changes) const;

    std::map<std::string, std::string> env_;
    std::optional<std::string> filePath_;
    mutable std::mutex mutex_;
    std::map<std::string, std::string> file_;
    // The file is settings.json, not MV_CONFIG_FILE.
    bool saved_ = false;
    std::map<std::string, Ignored> ignored_;
};
} // namespace mv
