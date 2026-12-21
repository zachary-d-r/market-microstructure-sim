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

    SummaryStatistics summarize(const std::vector<double> &values);
}