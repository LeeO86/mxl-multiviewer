#include "config/store.hpp"

#include "util/atomicfile.hpp"
#include "util/jsonutil.hpp"
#include "util/logging.hpp"

#include <filesystem>
#include <fstream>
#include <utility>

namespace mv
{
namespace
{
std::map<std::string, std::string> readFlatFile(std::string const& path)
{
    std::ifstream in(path);
    if (!in)
    {
        throw ConfigError("cannot read config file " + path);
    }
    std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    auto const root = json::parse(body, error);
    if (!error.empty() || !root.is<picojson::object>())
    {
        throw ConfigError("config file is not a JSON object");
    }
    std::map<std::string, std::string> out;
    for (auto const& [key, value] : root.get<picojson::object>())
    {
        if (!value.is<std::string>())
        {
            throw ConfigError("config value for " + key + " must be a string");
        }
        out.emplace(key, value.get<std::string>());
    }
    return out;
}

void writeFlatFile(std::string const& path, std::map<std::string, std::string> const& values)
{
    picojson::object obj;
    for (auto const& [key, value] : values)
    {
        obj[key] = picojson::value(value);
    }
    if (!writeFileAtomic(path, picojson::value(obj).serialize(true)))
    {
        throw ConfigError("cannot write config file");
    }
}
} // namespace

namespace
{
// Renames the file to `name`, or to `name`2, `name`3 when that exists. The new name; empty when it did not work.
std::string putAside(std::string const& path, std::string const& name)
{
    std::error_code ec;
    auto kept = name;
    for (int i = 2; std::filesystem::exists(kept, ec); ++i)
    {
        kept = name + std::to_string(i);
    }
    std::filesystem::rename(path, kept, ec);
    return ec ? std::string{} : kept;
}

// The entry in the list of ignored settings for a file that cannot be read.
constexpr char const* kWholeFile = "settings.json";
} // namespace

char const* settingSourceName(SettingSource source)
{
    switch (source)
    {
    case SettingSource::Env:
        return "environment";
    case SettingSource::File:
        return "file";
    case SettingSource::Default:
        return "default";
    }
    return "default";
}

ConfigStore::ConfigStore(std::map<std::string, std::string> env, std::optional<std::string> filePath)
    : env_(std::move(env))
    , filePath_(std::move(filePath))
{
    if (!filePath_)
    {
        if (auto const it = env_.find("MV_CONFIG_FILE"); it != env_.end() && !it->second.empty())
        {
            filePath_ = it->second;
        }
    }
    if (filePath_)
    {
        std::ifstream probe(*filePath_);
        if (probe)
        {
            loadFile();
        }
    }
}

void ConfigStore::loadFile()
{
    auto raw = readFlatFile(*filePath_);
    requireOneValue(raw);
    file_.clear();
    for (auto const& [key, value] : raw)
    {
        file_[canonicalSetting(key)] = value;
    }
}

void ConfigStore::openSaved(std::string const& stateDir, std::function<void(Config const&)> const& check)
{
    std::lock_guard lock{mutex_};
    if (filePath_)
    {
        return;
    }
    std::error_code ec;
    if (auto const old = stateDir + "/config.json"; std::filesystem::exists(old, ec))
    {
        auto const kept = putAside(old, old + ".old");
        logWarn("old_settings_put_aside", {{"file", old}, {"kept_as", kept.empty() ? old : kept}, {"reason", "saved by 1.5.0 or older, which did not use it at the start"}});
    }
    saved_ = true;
    filePath_ = stateDir + "/settings.json";
    if (!std::filesystem::exists(*filePath_, ec))
    {
        return;
    }
    auto const ignore = [&](std::string const& key, std::string const& value, std::string const& error) {
        ignored_[key] = {value, error};
        logError("saved_setting_ignored", {{"file", *filePath_}, {"setting", key}, {"error", error}});
    };
    try
    {
        loadFile();
    }
    catch (ConfigError const& ex)
    {
        ignore(kWholeFile, "", ex.what());
        return;
    }
    if (auto const it = file_.find("MV_STATE_DIR"); it != file_.end())
    {
        ignore(it->first, it->second, "this file is in the state directory, so it cannot name another one");
        file_.erase(it);
    }
    auto const problem = [&](std::map<std::string, std::string> const& values, bool withCheck = true) -> std::optional<std::string> {
        try
        {
            auto const config = loadConfig(env_, values);
            if (withCheck)
            {
                check(config);
            }
            return std::nullopt;
        }
        catch (std::exception const& ex)
        {
            return ex.what();
        }
    };
    // An environment that is not valid by itself is not for the saved settings to repair. A default port that is in
    // use can be: that may be the reason for a saved port.
    if (!problem(file_) || problem({}, false))
    {
        return;
    }
    // One after the other, and again while that helps, because one setting can need another one.
    auto const all = file_;
    auto left = all;
    std::map<std::string, std::string> errors;
    auto const pick = [&](bool withCheck) {
        file_.clear();
        left = all;
        for (bool more = true; more;)
        {
            more = false;
            for (auto it = left.begin(); it != left.end();)
            {
                auto next = file_;
                next.insert(*it);
                if (auto const error = problem(next, withCheck))
                {
                    errors[it->first] = *error;
                    ++it;
                    continue;
                }
                file_ = std::move(next);
                it = left.erase(it);
                more = true;
            }
        }
    };
    pick(true);
    if (problem(file_))
    {
        // No choice of saved settings makes the start possible, so they are not the reason: leave out invalid ones only.
        pick(false);
    }
    for (auto const& [key, value] : left)
    {
        ignore(key, value, errors[key]);
    }
}

std::map<std::string, ConfigStore::Ignored> ConfigStore::ignored() const
{
    std::lock_guard lock{mutex_};
    return ignored_;
}

std::vector<std::string> ConfigStore::fromFile() const
{
    std::lock_guard lock{mutex_};
    std::vector<std::string> out;
    for (auto const& [key, value] : file_)
    {
        if (!inEnvironment(key))
        {
            out.push_back(key);
        }
    }
    return out;
}

bool ConfigStore::editable(std::string const& key) const
{
    auto const name = canonicalSetting(key);
    return !inEnvironment(name) && !(saved_ && name == "MV_STATE_DIR");
}

Config ConfigStore::effectiveConfig() const
{
    std::lock_guard lock{mutex_};
    try
    {
        return loadConfig(env_, file_);
    }
    catch (ConfigError const& ex)
    {
        if (!file_.empty())
        {
            loadConfig(env_, {}); // throws when the environment is the reason
            throw ConfigError(std::string(ex.what()) + " (set in " + *filePath_ + ")");
        }
        throw;
    }
}

bool ConfigStore::inEnvironment(std::string const& name) const
{
    char const* alias = settingAlias(name);
    return env_.count(name) != 0 || (alias != nullptr && env_.count(alias) != 0);
}

SettingSource ConfigStore::sourceOf(std::string const& key) const
{
    std::lock_guard lock{mutex_};
    auto const name = canonicalSetting(key);
    if (inEnvironment(name))
    {
        return SettingSource::Env;
    }
    if (file_.count(name) != 0)
    {
        return SettingSource::File;
    }
    return SettingSource::Default;
}

std::optional<std::string> ConfigStore::effectiveValue(std::string const& key) const
{
    std::lock_guard lock{mutex_};
    auto const name = canonicalSetting(key);
    if (auto const it = env_.find(name); it != env_.end())
    {
        return it->second;
    }
    if (char const* alias = settingAlias(name); alias != nullptr && env_.count(alias) != 0)
    {
        return env_.at(alias);
    }
    if (auto const it = file_.find(name); it != file_.end())
    {
        return it->second;
    }
    for (auto const& def : settingSchema())
    {
        if (key == def.name && def.defaultValue != nullptr)
        {
            return std::string(def.defaultValue);
        }
    }
    return std::nullopt;
}

std::optional<std::string> ConfigStore::pinnedLayout(int head) const
{
    for (auto const& key : {"MV_OUT" + std::to_string(head) + "_LAYOUT", std::string("MV_ACTIVE_LAYOUT")})
    {
        auto const value = effectiveValue(key).value_or("");
        if (!value.empty() && sourceOf(key) == SettingSource::Env)
        {
            return value;
        }
    }
    return std::nullopt;
}

bool ConfigStore::hasFileLayer() const
{
    return filePath_.has_value();
}

std::optional<std::string> ConfigStore::filePath() const
{
    return filePath_;
}

std::string ConfigStore::renderEnvBlock() const
{
    auto const cfg = effectiveConfig();
    (void)cfg;
    std::string out;
    for (auto const& def : settingSchema())
    {
        if (std::string(def.name).rfind("MV_OUT", 0) == 0 && effectiveValue(def.name).value_or("").empty() && sourceOf(def.name) == SettingSource::Default)
        {
            continue;
        }
        auto const value = effectiveValue(def.name).value_or("");
        if (std::string(def.name) == "HOST_ID" && sourceOf(def.name) == SettingSource::Default)
        {
            out += std::string(def.name) + "=" + cfg.hostId + "\n";
            continue;
        }
        if (std::string(def.name) == "NMOS_SEED" && sourceOf(def.name) == SettingSource::Default)
        {
            out += std::string(def.name) + "=" + cfg.nmosSeed + "\n";
            continue;
        }
        out += std::string(def.name) + "=" + value + "\n";
    }
    return out;
}

std::map<std::string, std::string> ConfigStore::mergedFile(std::map<std::string, std::optional<std::string>> const& changes) const
{
    auto next = file_;
    for (auto const& [key, value] : changes)
    {
        auto const name = canonicalSetting(key);
        // An ignored one can always be removed, also when this version does not know it.
        if (!value && ignored_.count(name) != 0)
        {
            next.erase(name);
            continue;
        }
        if (!knownSetting(name))
        {
            throw ConfigError("unknown config key " + key);
        }
        if (inEnvironment(name))
        {
            throw ConfigError(name + " is set via the environment");
        }
        if (!editable(name))
        {
            throw ConfigError(name + " cannot be saved: the file with the saved settings is in that directory");
        }
        if (!value)
        {
            next.erase(name);
        }
        else
        {
            next[name] = *value;
        }
    }
    return next;
}

std::variant<ConfigStore::UpdateResult, std::string> ConfigStore::update(std::map<std::string, std::optional<std::string>> const& changes)
{
    std::lock_guard lock{mutex_};
    if (!filePath_)
    {
        return std::string("MV_CONFIG_FILE is not set");
    }
    try
    {
        auto const next = mergedFile(changes);
        auto const cfg = loadConfig(env_, next);
        // An ignored value stays in the file until it is changed.
        auto ignored = ignored_;
        for (auto const& change : changes)
        {
            ignored.erase(canonicalSetting(change.first));
        }
        if (ignored_.count(kWholeFile) != 0)
        {
            auto const kept = putAside(*filePath_, *filePath_ + ".broken");
            if (kept.empty())
            {
                throw ConfigError("cannot keep the unreadable file " + *filePath_ + " under another name");
            }
            logWarn("broken_settings_put_aside", {{"file", *filePath_}, {"kept_as", kept}});
            ignored.erase(kWholeFile);
        }
        auto written = next;
        for (auto const& [key, entry] : ignored)
        {
            written.emplace(key, entry.value);
        }
        writeFlatFile(*filePath_, written);
        file_ = next;
        ignored_ = std::move(ignored);
        UpdateResult result;
        result.config = cfg;
        for (auto const& [key, value] : changes)
        {
            (void)value;
            auto const name = canonicalSetting(key);
            result.changedKeys.push_back(name);
            for (auto const& def : settingSchema())
            {
                if (name == def.name && def.restart)
                {
                    result.restartRequired.push_back(name);
                }
            }
        }
        return result;
    }
    catch (ConfigError const& ex)
    {
        return std::string(ex.what());
    }
}
} // namespace mv
