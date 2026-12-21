#include "satistics.hpp"
#include <algorithm>
#include <cmath>

double statistics::mean(const std::vector<double> &values) {
    if (values.empty()) {
        throw std::invalid_argument("Values is empty...");
    }

    return std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
}

double statistics::median(const std::vector<double> &values) {
    if (values.empty()) {
        throw std::invalid_argument("Values is empty...");
    }

    std::vector<double> valCopy = values;
    std::sort(valCopy.begin(), valCopy.end());

    if (valCopy.size() % 2 == 0) {
        return (valCopy[valCopy.size() / 2] + valCopy[(valCopy.size() / 2) - 1]) / 2.0;
    }
    else {
        return valCopy[valCopy.size() / 2];
    }
}

double statistics::variance(const std::vector<double> &values) {
    if (values.size() < 2) {
        throw std::invalid_argument("Too few values...");
    }

    double mean = statistics::mean(values);
    double deviation = 0.0;

    for (const double value : values) {
        deviation += (value - mean) * (value - mean);
    }

    return deviation / (static_cast<double>(values.size()) - 1.0);
}

double statistics::standardDeviation(const std::vector<double> &values) {
    return std::sqrt(statistics::variance(values));
}

statistics::SummaryStatistics statistics::summarize(const std::vector<double> &values) {
    statistics::SummaryStatistics summary{};

    summary.mean = statistics::mean(values);
    summary.median = statistics::median(values);
    summary.variance = statistics::variance(values);
    summary.standardDeviation = std::sqrt(summary.variance);
    summary.min = *std::min_element(values.begin(), values.end());
    summary.max = *std::max_element(values.begin(), values.end());

    return summary;
}