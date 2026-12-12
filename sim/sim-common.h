/*
 * Small helpers shared by the simulation programs (wifi-ping.cc, library.cc).
 */
#ifndef BT_SIM_COMMON_H
#define BT_SIM_COMMON_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace bt
{

inline std::string
JoinColumns(const std::vector<std::string>& cols)
{
    std::string h;
    for (size_t i = 0; i < cols.size(); ++i) h += (i ? "," : "") + cols[i];
    return h;
}

// Creates the file with a header, or checks that an existing file has the same
// header, so rows from different program versions are never mixed.
// Returns an empty string on success, otherwise the error message.
inline std::string
PrepareCsv(const std::string& path, const std::string& header)
{
    std::ifstream in(path);
    std::string first;
    if (in.good() && std::getline(in, first) && !first.empty()) {
        if (first != header)
            return "output file " + path + " has a different header (written by another "
                   "program or version?); use a new --output file";
        return "";
    }
    in.close();
    std::ofstream out(path, std::ios::app);
    if (!out) return "cannot write output file " + path;
    out << header << "\n";
    return "";
}

// Percentile of an ascending-sorted vector, linear interpolation between closest
// ranks (numpy's default). NaN for an empty vector.
inline double
Percentile(const std::vector<double>& sorted, double p)
{
    if (sorted.empty()) return std::numeric_limits<double>::quiet_NaN();
    const double pos = p / 100.0 * (sorted.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(pos));
    const size_t hi = std::min(lo + 1, sorted.size() - 1);
    return sorted[lo] + (pos - lo) * (sorted[hi] - sorted[lo]);
}

inline double
Mean(const std::vector<double>& v)
{
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    double s = 0;
    for (double x : v) s += x;
    return s / v.size();
}

// Sample standard deviation; 0 for one value, NaN for none.
inline double
StdDev(const std::vector<double>& v)
{
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    if (v.size() == 1) return 0.0;
    const double m = Mean(v);
    double sq = 0;
    for (double x : v) sq += (x - m) * (x - m);
    return std::sqrt(sq / (v.size() - 1));
}

// Fixed-point number for CSV output; empty for NaN.
inline std::string
Num(double v, int precision = 4)
{
    if (std::isnan(v)) return "";
    std::ostringstream o;
    o << std::fixed << std::setprecision(precision) << v;
    return o.str();
}

// Node id from a trace context "/NodeList/<id>/...".
inline uint32_t
NodeIdFromContext(const std::string& context)
{
    const size_t start = std::string("/NodeList/").size();
    return static_cast<uint32_t>(
        std::stoul(context.substr(start, context.find('/', start) - start)));
}

} // namespace bt

#endif
