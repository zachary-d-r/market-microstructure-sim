#pragma once

#include <vector>
#include <numeric>

namespace statistics {

    struct SummaryStatistics {
        double mean;
        double median;
        double variance;
        double standardDeviation;
        double min;
        double max;
    };

    double mean(const std::vector<double> &values);

    double median(const std::vector<double> &values);

    double variance(const std::vector<double> &values);

    double standardDeviation(const std::vector<double> &values);

    double percentile(const std::vector<double> &values, double p);

    std::vector<double> percentiles(const std::vector<double> &values, const std::vector<double> &ps);

    SummaryStatistics summarize(const std::vector<double> &values);
}