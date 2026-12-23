#include "bench_support.hpp"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <iomanip>

namespace bench {

namespace {

// Strict unsigned parse: digits only, whole string, within [0, max].
std::uint64_t parseUnsigned(const std::string &flag, const std::string &text, std::uint64_t max) {
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) {
        throw std::invalid_argument(flag + ": expected a non-negative integer, got '" + text + "'");
    }
    errno = 0;
    const unsigned long long value = std::strtoull(text.c_str(), nullptr, 10);
    if (errno == ERANGE || value > max) {
        throw std::invalid_argument(flag + ": value " + text + " is out of range (max " +
                                    std::to_string(max) + ")");
    }
    return static_cast<std::uint64_t>(value);
}

// Strict signed parse: optional leading '-', then digits.
std::int64_t parseSigned(const std::string &flag, const std::string &text, std::int64_t min,
                         std::int64_t max) {
    const std::string digits = (!text.empty() && text[0] == '-') ? text.substr(1) : text;
    if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos) {
        throw std::invalid_argument(flag + ": expected an integer, got '" + text + "'");
    }
    errno = 0;
    const long long value = std::strtoll(text.c_str(), nullptr, 10);
    if (errno == ERANGE || value < min || value > max) {
        throw std::invalid_argument(flag + ": value " + text + " is out of range");
    }
    return static_cast<std::int64_t>(value);
}

std::uint8_t parseByte(const std::string &flag, const std::string &text) {
    return static_cast<std::uint8_t>(parseUnsigned(flag, text, std::numeric_limits<std::uint8_t>::max()));
}

bool parseBool(const std::string &flag, const std::string &text) {
    if (text == "on" || text == "true" || text == "1") { return true; }
    if (text == "off" || text == "false" || text == "0") { return false; }
    throw std::invalid_argument(flag + ": expected on/off, true/false or 1/0, got '" + text + "'");
}

int parseCount(const std::string &flag, const std::string &text) {
    return static_cast<int>(parseUnsigned(flag, text, static_cast<std::uint64_t>(std::numeric_limits<int>::max())));
}

}  // namespace

BenchmarkOptions parseOptions(const std::vector<std::string> &args, const BenchmarkOptions &defaults) {
    BenchmarkOptions options = defaults;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &flag = args[i];
        if (flag == "--help" || flag == "-h") {
            options.showHelp = true;
            continue;
        }
        if (i + 1 >= args.size()) {
            throw std::invalid_argument(flag + ": missing value (or unknown flag)");
        }
        const std::string &value = args[++i];

        if (flag == "--seed") {
            options.workload.seed = static_cast<std::uint32_t>(
                parseUnsigned(flag, value, std::numeric_limits<std::uint32_t>::max()));
        } else if (flag == "--events") {
            options.workload.events = parseUnsigned(flag, value, std::numeric_limits<std::uint64_t>::max());
        } else if (flag == "--limit-weight") {
            options.workload.limitWeight = parseByte(flag, value);
        } else if (flag == "--cancel-weight") {
            options.workload.cancellationWeight = parseByte(flag, value);
        } else if (flag == "--modify-weight") {
            options.workload.modificationWeight = parseByte(flag, value);
        } else if (flag == "--market-weight") {
            options.workload.marketWeight = parseByte(flag, value);
        } else if (flag == "--buy-probability") {
            options.workload.buyProbability = parseByte(flag, value);
        } else if (flag == "--min-price") {
            options.workload.minPrice = static_cast<Price>(parseSigned(
                flag, value, std::numeric_limits<Price>::min(), std::numeric_limits<Price>::max()));
        } else if (flag == "--max-price") {
            options.workload.maxPrice = static_cast<Price>(parseSigned(
                flag, value, std::numeric_limits<Price>::min(), std::numeric_limits<Price>::max()));
        } else if (flag == "--min-quantity") {
            options.workload.minQuantity = static_cast<Quantity>(parseSigned(
                flag, value, std::numeric_limits<Quantity>::min(), std::numeric_limits<Quantity>::max()));
        } else if (flag == "--max-quantity") {
            options.workload.maxQuantity = static_cast<Quantity>(parseSigned(
                flag, value, std::numeric_limits<Quantity>::min(), std::numeric_limits<Quantity>::max()));
        } else if (flag == "--passive-pricing") {
            options.workload.passivePricing = parseBool(flag, value);
        } else if (flag == "--min-buy-price") {
            options.workload.minBuyPrice = static_cast<Price>(parseSigned(
                flag, value, std::numeric_limits<Price>::min(), std::numeric_limits<Price>::max()));
        } else if (flag == "--max-buy-price") {
            options.workload.maxBuyPrice = static_cast<Price>(parseSigned(
                flag, value, std::numeric_limits<Price>::min(), std::numeric_limits<Price>::max()));
        } else if (flag == "--min-sell-price") {
            options.workload.minSellPrice = static_cast<Price>(parseSigned(
                flag, value, std::numeric_limits<Price>::min(), std::numeric_limits<Price>::max()));
        } else if (flag == "--max-sell-price") {
            options.workload.maxSellPrice = static_cast<Price>(parseSigned(
                flag, value, std::numeric_limits<Price>::min(), std::numeric_limits<Price>::max()));
        } else if (flag == "--initial-depth") {
            options.workload.initialDepth = static_cast<std::size_t>(
                parseUnsigned(flag, value, static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())));
        } else if (flag == "--target-depth") {
            options.workload.targetDepth = static_cast<std::size_t>(
                parseUnsigned(flag, value, static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())));
        } else if (flag == "--capacity") {
            options.poolCapacity = static_cast<std::size_t>(
                parseUnsigned(flag, value, static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())));
        } else if (flag == "--warmup") {
            options.warmupRuns = parseCount(flag, value);
        } else if (flag == "--runs") {
            options.measuredRuns = parseCount(flag, value);
        } else if (flag == "--csv") {
            if (value.empty()) { throw std::invalid_argument("--csv: empty path"); }
            options.csvPath = value;
        } else if (flag == "--book") {
            if (value == "standard") {
                options.runStandard = true;
                options.runPooled = false;
            } else if (value == "pooled") {
                options.runStandard = false;
                options.runPooled = true;
            } else if (value == "both") {
                options.runStandard = true;
                options.runPooled = true;
            } else {
                throw std::invalid_argument("--book: expected standard, pooled or both, got '" + value + "'");
            }
        } else {
            throw std::invalid_argument("unknown flag '" + flag + "'");
        }
    }
    return options;
}

std::string usage(const std::string &programName) {
    std::ostringstream out;
    out << "Usage: " << programName << " [options]\n"
        << "\nWorkload (passed to EventGenerator; defaults are GeneratorConfig's):\n"
        << "  --seed N             RNG seed\n"
        << "  --events N           number of events\n"
        << "  --limit-weight N     0-255\n"
        << "  --cancel-weight N    0-255\n"
        << "  --modify-weight N    0-255\n"
        << "  --market-weight N    0-255\n"
        << "  --buy-probability N  0-100 (percent)\n"
        << "  --min-price N  --max-price N\n"
        << "  --min-quantity N  --max-quantity N\n"
        << "  --passive-pricing on|off             buy/sell prices from separate non-crossing ranges\n"
        << "  --min-buy-price N  --max-buy-price N    passive buy range (ticks)\n"
        << "  --min-sell-price N  --max-sell-price N  passive sell range (ticks)\n"
        << "  --initial-depth N    resting orders placed before the measured stream (needs passive pricing)\n"
        << "  --target-depth N     resting-order target for state-dependent event selection (0: off)\n"
        << "\nBooks:\n"
        << "  --book standard|pooled|both   which implementations to run (default both)\n"
        << "  --capacity N         PooledStorage capacity (default: number of events)\n"
        << "\nRuns:\n"
        << "  --warmup N           untimed warm-up runs per book\n"
        << "  --runs N             measured runs per book\n"
        << "\nOutput:\n"
        << "  --csv PATH           also write results as CSV (e.g. results/replay.csv)\n"
        << "  --help\n";
    return out.str();
}

std::size_t effectivePoolCapacity(const BenchmarkOptions &options) {
    if (options.poolCapacity.has_value()) { return options.poolCapacity.value(); }
    return options.workload.initialDepth + static_cast<std::size_t>(options.workload.events);
}

GeneratedWorkload generateWorkload(const GeneratorConfig &workload) {
    EventGenerator generator(workload);
    return generator.generateEvents();
}

std::string describeWorkload(const GeneratorConfig &workload) {
    std::ostringstream out;
    out << "seed " << workload.seed << ", " << workload.events << " events, weights L/C/Mo/Mk "
        << static_cast<int>(workload.limitWeight) << '/' << static_cast<int>(workload.cancellationWeight) << '/'
        << static_cast<int>(workload.modificationWeight) << '/' << static_cast<int>(workload.marketWeight)
        << ", buy " << static_cast<int>(workload.buyProbability) << "%, price " << workload.minPrice << '-'
        << workload.maxPrice << ", qty " << workload.minQuantity << '-' << workload.maxQuantity << ", passive ";
    if (workload.passivePricing) {
        out << "on (buy " << workload.minBuyPrice << '-' << workload.maxBuyPrice << ", sell " << workload.minSellPrice
            << '-' << workload.maxSellPrice << ')';
    } else {
        out << "off";
    }
    out << ", initial depth " << workload.initialDepth << ", target depth " << workload.targetDepth;
    return out.str();
}

std::string csvEscape(const std::string &field) {
    if (field.find_first_of(",\"\r\n") == std::string::npos) { return field; }
    std::string quoted = "\"";
    for (char c : field) {
        if (c == '"') { quoted += "\"\""; } else { quoted += c; }
    }
    quoted += '"';
    return quoted;
}

std::string csvLine(const std::vector<std::string> &fields) {
    std::string line;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) { line += ','; }
        line += csvEscape(fields[i]);
    }
    return line;
}

std::string formatDouble(double value, int decimals) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(decimals) << value;
    return out.str();
}

void writeCsv(const std::string &path, const std::vector<std::string> &header,
              const std::vector<std::vector<std::string>> &rows) {
    for (std::size_t r = 0; r < rows.size(); ++r) {
        if (rows[r].size() != header.size()) {
            throw std::invalid_argument("CSV row " + std::to_string(r) + " has " + std::to_string(rows[r].size()) +
                                        " fields, header has " + std::to_string(header.size()));
        }
    }
    const std::filesystem::path filePath(path);
    if (filePath.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(filePath.parent_path(), ec);
    }
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out) { throw std::runtime_error("cannot open '" + path + "' for writing"); }
    out << csvLine(header) << '\n';
    for (const std::vector<std::string> &row : rows) { out << csvLine(row) << '\n'; }
    out.flush();
    if (!out) { throw std::runtime_error("failed writing '" + path + "'"); }
}

}  // namespace bench
