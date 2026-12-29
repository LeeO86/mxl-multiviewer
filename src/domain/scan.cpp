#include "domain/scan.hpp"

#include "util/jsonutil.hpp"
#include "util/uuid.hpp"

#include <filesystem>
#include <fstream>

namespace mv
{
namespace
{
std::optional<picojson::value> readJson(std::filesystem::path const& file)
{
    std::ifstream in(file);
    if (!in)
    {
        return std::nullopt;
    }
    std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    auto const root = json::parse(body, error);
    if (!error.empty())
    {
        return std::nullopt;
    }
    return root;
}

bool mirrorFlag(picojson::value const& root)
{
    if (!root.is<picojson::object>())
    {
        return false;
    }
    auto const& obj = root.get<picojson::object>();
    auto const it = obj.find("x-mxl-fabrics-agent");
    if (it == obj.end() || !it->second.is<picojson::object>())
    {
        return false;
    }
    auto const& marker = it->second.get<picojson::object>();
    auto const flag = marker.find("mirror");
    return flag != marker.end() && flag->second.is<bool>() && flag->second.get<bool>();
}
} // namespace

std::optional<std::string> readDomainId(std::string const& domainDir)
{
    auto const root = readJson(std::filesystem::path(domainDir) / "domain_def.json");
    if (!root)
    {
        return std::nullopt;
    }
    auto id = json::fieldString(*root, "id");
    return id ? std::optional(canonicalUuid(std::move(*id))) : std::nullopt;
}

bool isMirrorDomain(std::string const& domainDir)
{
    auto const root = readJson(std::filesystem::path(domainDir) / "domain_def.json");
    return root && mirrorFlag(*root);
}

std::vector<DomainInfo> scanDomains(std::string const& root)
{
    std::vector<DomainInfo> out;
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec))
    {
        return out;
    }
    for (auto const& entry : std::filesystem::directory_iterator(root, ec))
    {
        if (ec || !entry.is_directory())
        {
            continue;
        }
        auto const def = readJson(entry.path() / "domain_def.json");
        if (!def)
        {
            continue;
        }
        auto const id = json::fieldString(*def, "id");
        if (!id || id->empty())
        {
            continue;
        }
        DomainInfo info;
        info.path = entry.path().string();
        info.id = canonicalUuid(*id);
        info.label = json::fieldString(*def, "label").value_or("");
        info.mirror = mirrorFlag(*def);
        out.push_back(std::move(info));
    }
    return out;
}

std::string flowDir(std::string const& domainDir, std::string const& flowId)
{
    return (std::filesystem::path(domainDir) / (flowId + ".mxl-flow")).string();
}

std::optional<DomainInfo> resolveDomain(std::string const& root, std::string const& id, std::string const& flowId, std::string const& liveFlow)
{
    return resolveDomain(scanDomains(root), id, flowId, liveFlow);
}

std::shared_ptr<std::vector<DomainInfo> const> DomainScan::refresh()
{
    auto const domains = std::make_shared<std::vector<DomainInfo> const>(scanDomains(root_));
    std::lock_guard lock{mu_};
    domains_ = domains;
    scannedAt_ = std::chrono::steady_clock::now();
    return domains;
}

std::optional<DomainInfo> DomainScan::resolve(std::string const& id, std::string const& flowId, std::string const& liveFlow)
{
    std::shared_ptr<std::vector<DomainInfo> const> domains;
    {
        std::lock_guard lock{mu_};
        auto const now = std::chrono::steady_clock::now();
        if (domains_ && now - scannedAt_ < std::chrono::seconds(1))
        {
            domains = domains_;
        }
    }
    if (domains)
    {
        std::error_code ec;
        auto const found = resolveDomain(*domains, id, flowId, liveFlow);
        if (found && std::filesystem::exists(found->path, ec))
        {
            return found;
        }
    }
    return resolveDomain(*refresh(), id, flowId, liveFlow);
}

std::optional<DomainInfo> resolveDomain(std::vector<DomainInfo> const& domains, std::string const& id, std::string const& flowId, std::string const& liveFlow)
{
    std::optional<DomainInfo> best;
    int bestRank = -1;
    for (auto const& domain : domains)
    {
        if (domain.id != id)
        {
            continue;
        }
        std::error_code ec;
        auto const flow = flowDir(domain.path, flowId);
        bool const hasFlow = !flowId.empty() && std::filesystem::exists(flow, ec);
        int const rank = (hasFlow ? 4 : 0) + (flow == liveFlow ? 2 : 0) + (domain.mirror ? 0 : 1);
        if (rank > bestRank)
        {
            best = domain;
            bestRank = rank;
        }
    }
    return best;
}
} // namespace mv
