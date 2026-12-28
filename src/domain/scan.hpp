#pragma once

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mv
{
struct DomainInfo
{
    std::string path;
    std::string id;
    std::string label;
    bool mirror = false;
};

// Direct children of root that contain domain_def.json. Identity is the id field.
// Mirror domains (x-mxl-fabrics-agent.mirror == true) are included. Unknown JSON fields are ignored.
std::vector<DomainInfo> scanDomains(std::string const& root);
// The domain with this id. A mirror can carry the id of its origin, so there may be several: the one that
// has the flow `flowId` on disk wins, then `liveFlow` (the flow directory the reader found alive), then an
// original before a mirror.
std::optional<DomainInfo> resolveDomain(std::string const& root, std::string const& id, std::string const& flowId = {}, std::string const& liveFlow = {});
std::optional<DomainInfo> resolveDomain(std::vector<DomainInfo> const& domains, std::string const& id, std::string const& flowId = {}, std::string const& liveFlow = {});

// scanDomains() reads every domain_def.json, and the readers resolve their domain at every pass. They share one
// scan that is at most a second old. A domain that is not in it, or gone from the disk, is looked for at once.
class DomainScan
{
public:
    explicit DomainScan(std::string root) : root_(std::move(root)) {}
    std::optional<DomainInfo> resolve(std::string const& id, std::string const& flowId, std::string const& liveFlow);
    std::shared_ptr<std::vector<DomainInfo> const> refresh();

private:
    std::string root_;
    std::mutex mu_;
    std::shared_ptr<std::vector<DomainInfo> const> domains_;
    std::chrono::steady_clock::time_point scannedAt_{};
};
// <domain>/<flow id>.mxl-flow
std::string flowDir(std::string const& domainDir, std::string const& flowId);
bool isMirrorDomain(std::string const& domainDir);
std::optional<std::string> readDomainId(std::string const& domainDir);
} // namespace mv
