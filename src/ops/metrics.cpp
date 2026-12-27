#include "ops/metrics.hpp"

#include <algorithm>
#include <sstream>

namespace mv
{
std::string Metrics::labelText(Labels const& labels)
{
    if (labels.empty())
    {
        return {};
    }
    std::ostringstream out;
    out << '{';
    for (std::size_t i = 0; i < labels.size(); ++i)
    {
        if (i != 0)
        {
            out << ',';
        }
        out << labels[i].first << "=\"" << labels[i].second << '"';
    }
    out << '}';
    return out.str();
}

std::string Metrics::key(std::string const& name, Labels const& labels)
{
    auto sorted = labels;
    std::sort(sorted.begin(), sorted.end());
    return name + labelText(sorted);
}

void Metrics::inc(std::string const& name, Labels const& labels, double value)
{
    std::lock_guard lock{mutex_};
    series_[key(name, labels)].value += value;
}

void Metrics::set(std::string const& name, Labels const& labels, double value)
{
    std::lock_guard lock{mutex_};
    auto& series = series_[key(name, labels)];
    series.gauge = true;
    series.value = value;
}

void Metrics::observe(std::string const& name, Labels const& labels, double seconds)
{
    std::lock_guard lock{mutex_};
    auto& hist = histograms_[key(name, labels)];
    if (hist.buckets.empty())
    {
        hist.buckets.assign(bounds_.size(), 0);
    }
    ++hist.count;
    hist.sum += seconds;
    for (std::size_t i = 0; i < bounds_.size(); ++i)
    {
        if (seconds <= bounds_[i])
        {
            ++hist.buckets[i];
        }
    }
}

void startHeadCounters(Metrics& metrics, int head)
{
    for (auto const* name : {"output_frames_total", "output_frames_late_total", "output_frames_missed_total"})
    {
        metrics.inc(name, {{"head", std::to_string(head)}}, 0);
    }
}

std::string Metrics::render() const
{
    std::lock_guard lock{mutex_};
    std::ostringstream out;
    // The stream's default of 6 digits rounded counters above a million (a head's frames after 6 hours).
    out.precision(15);
    // One `# TYPE` line before the first series of a name. The map sorts `name_x` before `name{`, so a
    // name's series can be apart: they are grouped first, as the text format asks for.
    std::map<std::string, std::vector<std::pair<std::string, Series>>> families;
    for (auto const& [name, series] : series_)
    {
        families[name.substr(0, name.find('{'))].emplace_back(name, series);
    }
    for (auto const& [family, members] : families)
    {
        out << "# TYPE mxl_multiviewer_" << family << (family.ends_with("_total") ? " counter\n" : " gauge\n");
        for (auto const& [name, series] : members)
        {
            out << "mxl_multiviewer_" << name << ' ' << series.value << '\n';
        }
    }
    std::string lastFamily;
    for (auto const& [name, hist] : histograms_)
    {
        auto const base = name.substr(0, name.find('{'));
        if (base != lastFamily)
        {
            out << "# TYPE mxl_multiviewer_" << base << " histogram\n";
            lastFamily = base;
        }
        auto const labels = name.find('{') == std::string::npos ? std::string{} : name.substr(name.find('{'));
        std::uint64_t cumulative = 0;
        for (std::size_t i = 0; i < bounds_.size(); ++i)
        {
            cumulative += hist.buckets[i];
            // buckets were stored as cumulative-or-not? observe increments every bucket the sample falls into,
            // which is already "le" cumulative if we increment all buckets >= value. We increment all bounds the
            // sample is <=, so each bucket count is already cumulative. Don't sum again.
        }
        (void)cumulative;
        for (std::size_t i = 0; i < bounds_.size(); ++i)
        {
            out << "mxl_multiviewer_" << base << "_bucket{le=\"" << bounds_[i] << "\"";
            if (!labels.empty())
            {
                out << ',' << labels.substr(1, labels.size() - 2);
            }
            out << "} " << hist.buckets[i] << '\n';
        }
        out << "mxl_multiviewer_" << base << "_bucket{le=\"+Inf\"" << (labels.empty() ? "" : "," + labels.substr(1, labels.size() - 2)) << "} " << hist.count << '\n';
        out << "mxl_multiviewer_" << base << "_sum" << labels << ' ' << hist.sum << '\n';
        out << "mxl_multiviewer_" << base << "_count" << labels << ' ' << hist.count << '\n';
    }
    return out.str();
}
} // namespace mv
