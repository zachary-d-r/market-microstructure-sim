// Unit tests for the statistics library (namespace statistics).
//
// Public interface under test:
//   double mean(const std::vector<double>&);
//   double median(const std::vector<double>&);
//   double variance(const std::vector<double>&);          // sample, n - 1
//   double standardDeviation(const std::vector<double>&); // sqrt(sample variance)
//   SummaryStatistics summarize(const std::vector<double>&);
//
// Contract checked here:
//   - mean / median of an empty vector throw std::invalid_argument.
//   - variance / standardDeviation / summarize need at least two observations
//     and throw std::invalid_argument otherwise.
//   - Inputs are taken by const reference and must come back unchanged
//     (median sorts a copy, not the caller's vector).
//
// Floating point: results that are exact in binary (small integers, halves)
// are compared with EXPECT_DOUBLE_EQ. Anything that involves a rounded
// division or sqrt uses a relative tolerance (expectClose).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <vector>

// The header is currently named include/satistics.hpp. Accept either spelling
// so this file keeps building if it is renamed to statistics.hpp.
#if __has_include("statistics.hpp")
#include "statistics.hpp"
#else
#include "satistics.hpp"
#endif

namespace {

// |actual - expected| <= relTol * max(1, |expected|).
void expectClose(double actual, double expected, double relTol = 1e-12) {
    const double scale = std::max(1.0, std::fabs(expected));
    EXPECT_NEAR(actual, expected, relTol * scale);
}

// The reference dataset from the spec.
std::vector<double> referenceData() { return {2.0, 4.0, 4.0, 4.0, 5.0, 5.0, 7.0, 9.0}; }

// Independent reference implementations (two-pass, straightforward) used for
// the large-dataset checks.
double referenceMean(const std::vector<double>& values) {
    long double sum = 0.0L;
    for (double value : values) { sum += static_cast<long double>(value); }
    return static_cast<double>(sum / static_cast<long double>(values.size()));
}

double referenceSampleVariance(const std::vector<double>& values) {
    const long double m = static_cast<long double>(referenceMean(values));
    long double sum = 0.0L;
    for (double value : values) {
        const long double d = static_cast<long double>(value) - m;
        sum += d * d;
    }
    return static_cast<double>(sum / static_cast<long double>(values.size() - 1));
}

}  // namespace

// ===========================================================================
// Reference dataset {2, 4, 4, 4, 5, 5, 7, 9}
// ===========================================================================

// The canonical worked example: every statistic has a known closed form.
TEST(StatisticsReferenceTest, MeanIsFive) {
    EXPECT_DOUBLE_EQ(statistics::mean(referenceData()), 5.0);
}

TEST(StatisticsReferenceTest, MedianIsFourPointFive) {
    EXPECT_DOUBLE_EQ(statistics::median(referenceData()), 4.5);
}

// Sum of squared deviations is 32; sample variance divides by n - 1 = 7.
// (Population variance would be 4.0, so this also rules out an n denominator.)
TEST(StatisticsReferenceTest, SampleVarianceIsThirtyTwoSevenths) {
    const double v = statistics::variance(referenceData());
    expectClose(v, 32.0 / 7.0);
    EXPECT_GT(std::fabs(v - 4.0), 0.5) << "looks like population variance";
}

TEST(StatisticsReferenceTest, SampleStandardDeviationIsSqrtThirtyTwoSevenths) {
    expectClose(statistics::standardDeviation(referenceData()), std::sqrt(32.0 / 7.0));
}

TEST(StatisticsReferenceTest, SummarizeMatchesEveryField) {
    const statistics::SummaryStatistics s = statistics::summarize(referenceData());
    EXPECT_DOUBLE_EQ(s.mean, 5.0);
    EXPECT_DOUBLE_EQ(s.median, 4.5);
    expectClose(s.variance, 32.0 / 7.0);
    expectClose(s.standardDeviation, std::sqrt(32.0 / 7.0));
    EXPECT_DOUBLE_EQ(s.min, 2.0);
    EXPECT_DOUBLE_EQ(s.max, 9.0);
}

// ===========================================================================
// Empty vectors
// ===========================================================================

// There is no meaningful mean or median of nothing; silently returning 0 or
// NaN would hide bugs upstream.
TEST(StatisticsEmptyTest, MeanThrowsInvalidArgument) {
    const std::vector<double> empty;
    EXPECT_THROW(statistics::mean(empty), std::invalid_argument);
}

TEST(StatisticsEmptyTest, MedianThrowsInvalidArgument) {
    const std::vector<double> empty;
    EXPECT_THROW(statistics::median(empty), std::invalid_argument);
}

TEST(StatisticsEmptyTest, VarianceThrowsInvalidArgument) {
    const std::vector<double> empty;
    EXPECT_THROW(statistics::variance(empty), std::invalid_argument);
}

TEST(StatisticsEmptyTest, StandardDeviationThrowsInvalidArgument) {
    const std::vector<double> empty;
    EXPECT_THROW(statistics::standardDeviation(empty), std::invalid_argument);
}

// summarize must check before touching min_element / max_element, which would
// dereference end() on an empty vector.
TEST(StatisticsEmptyTest, SummarizeThrowsInvalidArgument) {
    const std::vector<double> empty;
    EXPECT_THROW(statistics::summarize(empty), std::invalid_argument);
}

// ===========================================================================
// Single element
// ===========================================================================

// Mean and median of one value are that value.
TEST(StatisticsSingleTest, MeanIsTheValue) {
    EXPECT_DOUBLE_EQ(statistics::mean({-3.25}), -3.25);
}

TEST(StatisticsSingleTest, MedianIsTheValue) {
    EXPECT_DOUBLE_EQ(statistics::median({-3.25}), -3.25);
}

// Sample variance with n = 1 divides by zero; it must be rejected instead.
TEST(StatisticsSingleTest, VarianceThrowsInvalidArgument) {
    EXPECT_THROW(statistics::variance({7.0}), std::invalid_argument);
}

TEST(StatisticsSingleTest, StandardDeviationThrowsInvalidArgument) {
    EXPECT_THROW(statistics::standardDeviation({7.0}), std::invalid_argument);
}

TEST(StatisticsSingleTest, SummarizeThrowsInvalidArgument) {
    EXPECT_THROW(statistics::summarize({7.0}), std::invalid_argument);
}

// ===========================================================================
// Two elements: the smallest valid input for every function
// ===========================================================================

// {1, 3}: mean 2, median 2 (average of the two), sample variance
// ((1-2)^2 + (3-2)^2) / 1 = 2, sd sqrt(2).
TEST(StatisticsTwoTest, AllStatistics) {
    const std::vector<double> values = {3.0, 1.0};
    EXPECT_DOUBLE_EQ(statistics::mean(values), 2.0);
    EXPECT_DOUBLE_EQ(statistics::median(values), 2.0);
    EXPECT_DOUBLE_EQ(statistics::variance(values), 2.0);
    expectClose(statistics::standardDeviation(values), std::sqrt(2.0));

    const statistics::SummaryStatistics s = statistics::summarize(values);
    EXPECT_DOUBLE_EQ(s.mean, 2.0);
    EXPECT_DOUBLE_EQ(s.median, 2.0);
    EXPECT_DOUBLE_EQ(s.variance, 2.0);
    expectClose(s.standardDeviation, std::sqrt(2.0));
    EXPECT_DOUBLE_EQ(s.min, 1.0);
    EXPECT_DOUBLE_EQ(s.max, 3.0);
}

// The two-element median must average, not pick one side.
TEST(StatisticsTwoTest, MedianAveragesBothValues) {
    EXPECT_DOUBLE_EQ(statistics::median({10.0, 20.0}), 15.0);
    EXPECT_DOUBLE_EQ(statistics::median({20.0, 10.0}), 15.0);
}

// ===========================================================================
// Odd and even sample sizes (median)
// ===========================================================================

// Odd n: the single middle element after sorting.
TEST(StatisticsMedianTest, OddSizeReturnsMiddleElement) {
    EXPECT_DOUBLE_EQ(statistics::median({1.0, 2.0, 3.0}), 2.0);
    EXPECT_DOUBLE_EQ(statistics::median({5.0, 1.0, 4.0, 2.0, 3.0}), 3.0);
}

// Even n: the average of the two middle elements after sorting.
TEST(StatisticsMedianTest, EvenSizeAveragesTwoMiddleElements) {
    EXPECT_DOUBLE_EQ(statistics::median({1.0, 2.0, 3.0, 4.0}), 2.5);
    EXPECT_DOUBLE_EQ(statistics::median({6.0, 1.0, 5.0, 2.0, 4.0, 3.0}), 3.5);
}

// Odd and even sizes for the other statistics, against hand-computed values.
// {1,2,3,4,5}: mean 3, sum sq dev 10, var 10/4 = 2.5.
// {1,2,3,4}:   mean 2.5, sum sq dev 5, var 5/3.
TEST(StatisticsSizeTest, OddAndEvenSizeMeanAndVariance) {
    const std::vector<double> odd = {1.0, 2.0, 3.0, 4.0, 5.0};
    EXPECT_DOUBLE_EQ(statistics::mean(odd), 3.0);
    EXPECT_DOUBLE_EQ(statistics::variance(odd), 2.5);
    expectClose(statistics::standardDeviation(odd), std::sqrt(2.5));

    const std::vector<double> even = {1.0, 2.0, 3.0, 4.0};
    EXPECT_DOUBLE_EQ(statistics::mean(even), 2.5);
    expectClose(statistics::variance(even), 5.0 / 3.0);
    expectClose(statistics::standardDeviation(even), std::sqrt(5.0 / 3.0));
}

// ===========================================================================
// Negative and mixed-sign values
// ===========================================================================

// All negative: {-5, -1, -3}. Mean -3, median -3, var (4+4+0)/2 = 4, sd 2.
TEST(StatisticsSignTest, AllNegativeValues) {
    const std::vector<double> values = {-5.0, -1.0, -3.0};
    EXPECT_DOUBLE_EQ(statistics::mean(values), -3.0);
    EXPECT_DOUBLE_EQ(statistics::median(values), -3.0);
    EXPECT_DOUBLE_EQ(statistics::variance(values), 4.0);
    EXPECT_DOUBLE_EQ(statistics::standardDeviation(values), 2.0);
    const statistics::SummaryStatistics s = statistics::summarize(values);
    EXPECT_DOUBLE_EQ(s.min, -5.0);
    EXPECT_DOUBLE_EQ(s.max, -1.0);
}

// Mixed signs that cancel: {-4, -2, 2, 4}. Mean 0, median 0,
// var (16+4+4+16)/3 = 40/3.
TEST(StatisticsSignTest, MixedSignsCancelInMean) {
    const std::vector<double> values = {2.0, -4.0, 4.0, -2.0};
    EXPECT_DOUBLE_EQ(statistics::mean(values), 0.0);
    EXPECT_DOUBLE_EQ(statistics::median(values), 0.0);
    expectClose(statistics::variance(values), 40.0 / 3.0);
    const statistics::SummaryStatistics s = statistics::summarize(values);
    EXPECT_DOUBLE_EQ(s.min, -4.0);
    EXPECT_DOUBLE_EQ(s.max, 4.0);
}

// Variance is shift-invariant: moving every value by a constant changes the
// mean and median by that constant and leaves variance unchanged.
TEST(StatisticsSignTest, ShiftingByNegativeConstantKeepsVariance) {
    const std::vector<double> base = referenceData();
    std::vector<double> shifted;
    for (double value : base) { shifted.push_back(value - 100.0); }
    EXPECT_DOUBLE_EQ(statistics::mean(shifted), -95.0);
    EXPECT_DOUBLE_EQ(statistics::median(shifted), -95.5);
    expectClose(statistics::variance(shifted), 32.0 / 7.0);
}

// ===========================================================================
// Identical observations
// ===========================================================================

// No spread: variance and sd must be exactly 0 (not a tiny negative that
// would make sqrt return NaN).
TEST(StatisticsIdenticalTest, ZeroSpread) {
    const std::vector<double> values(9, 42.5);
    EXPECT_DOUBLE_EQ(statistics::mean(values), 42.5);
    EXPECT_DOUBLE_EQ(statistics::median(values), 42.5);
    EXPECT_DOUBLE_EQ(statistics::variance(values), 0.0);
    EXPECT_DOUBLE_EQ(statistics::standardDeviation(values), 0.0);
    const statistics::SummaryStatistics s = statistics::summarize(values);
    EXPECT_DOUBLE_EQ(s.min, 42.5);
    EXPECT_DOUBLE_EQ(s.max, 42.5);
    EXPECT_FALSE(std::isnan(s.standardDeviation));
}

TEST(StatisticsIdenticalTest, TwoIdenticalValues) {
    const std::vector<double> values = {-1.5, -1.5};
    EXPECT_DOUBLE_EQ(statistics::variance(values), 0.0);
    EXPECT_DOUBLE_EQ(statistics::standardDeviation(values), 0.0);
}

// ===========================================================================
// Unsorted observations
// ===========================================================================

// Median must sort; order of input must not change any result.
TEST(StatisticsUnsortedTest, ResultsIndependentOfOrder) {
    const std::vector<double> sorted = referenceData();
    const std::vector<double> scrambled = {9.0, 4.0, 2.0, 5.0, 7.0, 4.0, 5.0, 4.0};
    const std::vector<double> reversed(sorted.rbegin(), sorted.rend());

    for (const std::vector<double>* values : {&scrambled, &reversed}) {
        EXPECT_DOUBLE_EQ(statistics::mean(*values), 5.0);
        EXPECT_DOUBLE_EQ(statistics::median(*values), 4.5);
        expectClose(statistics::variance(*values), 32.0 / 7.0);
        const statistics::SummaryStatistics s = statistics::summarize(*values);
        EXPECT_DOUBLE_EQ(s.min, 2.0);
        EXPECT_DOUBLE_EQ(s.max, 9.0);
    }
}

// Min and max at the ends of the input, or in the middle, must both be found.
TEST(StatisticsUnsortedTest, MinMaxFoundAnywhere) {
    const statistics::SummaryStatistics a = statistics::summarize({3.0, -8.0, 11.0, 0.0});
    EXPECT_DOUBLE_EQ(a.min, -8.0);
    EXPECT_DOUBLE_EQ(a.max, 11.0);
    const statistics::SummaryStatistics b = statistics::summarize({11.0, 3.0, 0.0, -8.0});
    EXPECT_DOUBLE_EQ(b.min, -8.0);
    EXPECT_DOUBLE_EQ(b.max, 11.0);
}

// ===========================================================================
// Fractional values
// ===========================================================================

// {0.1, 0.2, 0.3}: none is exact in binary, so tolerances are required.
// mean 0.2, median 0.2, var (0.01 + 0 + 0.01) / 2 = 0.01, sd 0.1.
TEST(StatisticsFractionalTest, DecimalFractions) {
    const std::vector<double> values = {0.3, 0.1, 0.2};
    expectClose(statistics::mean(values), 0.2);
    EXPECT_DOUBLE_EQ(statistics::median(values), 0.2);
    expectClose(statistics::variance(values), 0.01);
    expectClose(statistics::standardDeviation(values), 0.1);
}

// Even-size median of fractions averages two non-integers.
TEST(StatisticsFractionalTest, EvenMedianOfFractions) {
    expectClose(statistics::median({1.25, 0.5, 2.75, 1.75}), 1.5);
}

// Mixed fractional values with a hand-computed result:
// {1.5, 2.5, -0.5, 4.5}: mean 2, deviations -0.5, 0.5, -2.5, 2.5,
// squares sum 0.25+0.25+6.25+6.25 = 13, var 13/3.
TEST(StatisticsFractionalTest, MixedSignFractions) {
    const std::vector<double> values = {1.5, 2.5, -0.5, 4.5};
    EXPECT_DOUBLE_EQ(statistics::mean(values), 2.0);
    EXPECT_DOUBLE_EQ(statistics::median(values), 2.0);
    expectClose(statistics::variance(values), 13.0 / 3.0);
    expectClose(statistics::standardDeviation(values), std::sqrt(13.0 / 3.0));
}

// ===========================================================================
// Large datasets
// ===========================================================================

// 1..N with N = 1,000,000 has closed forms:
// mean = median = (N + 1) / 2, sample variance = N (N + 1) / 12.
TEST(StatisticsLargeTest, OneToOneMillionClosedForm) {
    const std::size_t n = 1'000'000;
    std::vector<double> values;
    values.reserve(n);
    for (std::size_t i = 1; i <= n; ++i) { values.push_back(static_cast<double>(i)); }

    const double nd = static_cast<double>(n);
    const double expectedMean = (nd + 1.0) / 2.0;
    const double expectedVariance = nd * (nd + 1.0) / 12.0;

    expectClose(statistics::mean(values), expectedMean, 1e-12);
    EXPECT_DOUBLE_EQ(statistics::median(values), expectedMean);
    expectClose(statistics::variance(values), expectedVariance, 1e-10);

    const statistics::SummaryStatistics s = statistics::summarize(values);
    expectClose(s.mean, expectedMean, 1e-12);
    EXPECT_DOUBLE_EQ(s.median, expectedMean);
    expectClose(s.variance, expectedVariance, 1e-10);
    expectClose(s.standardDeviation, std::sqrt(expectedVariance), 1e-10);
    EXPECT_DOUBLE_EQ(s.min, 1.0);
    EXPECT_DOUBLE_EQ(s.max, nd);
}

// A shuffled large sample (fixed seed, so deterministic) against an
// independent long-double reference. Values look like prices with noise.
TEST(StatisticsLargeTest, ShuffledRandomSampleMatchesReference) {
    std::mt19937 rng(20261221u);
    std::uniform_real_distribution<double> dist(-500.0, 1500.0);
    std::vector<double> values;
    values.reserve(500'001);  // odd size
    for (int i = 0; i < 500'001; ++i) { values.push_back(dist(rng)); }

    std::vector<double> sorted = values;
    std::sort(sorted.begin(), sorted.end());
    const double expectedMedian = sorted[sorted.size() / 2];

    expectClose(statistics::mean(values), referenceMean(values), 1e-10);
    EXPECT_DOUBLE_EQ(statistics::median(values), expectedMedian);
    expectClose(statistics::variance(values), referenceSampleVariance(values), 1e-10);

    const statistics::SummaryStatistics s = statistics::summarize(values);
    EXPECT_DOUBLE_EQ(s.min, sorted.front());
    EXPECT_DOUBLE_EQ(s.max, sorted.back());
}

// Large common offset (prices around 1e9 ticks, tiny spread). A naive
// sum-of-squares formula (E[x^2] - E[x]^2) loses everything to cancellation
// here; a two-pass mean-then-deviation algorithm does not.
TEST(StatisticsLargeTest, LargeOffsetSmallSpreadIsNumericallyStable) {
    std::vector<double> values;
    const double offset = 1e9;
    for (int i = 0; i < 100'000; ++i) {
        values.push_back(offset + static_cast<double>(i % 4));  // 0,1,2,3 pattern
    }
    // Pattern 0,1,2,3 repeated: mean offset + 1.5,
    // sum sq dev = n/4 * (2.25 + 0.25 + 0.25 + 2.25) = n * 1.25.
    const double n = 100'000.0;
    expectClose(statistics::mean(values), offset + 1.5, 1e-15);
    EXPECT_DOUBLE_EQ(statistics::median(values), offset + 1.5);
    expectClose(statistics::variance(values), n * 1.25 / (n - 1.0), 1e-9);
}

// ===========================================================================
// Input preservation
// ===========================================================================

// The functions take const&, but median sorts. It must sort a copy; the
// caller's order must be untouched by every function.
TEST(StatisticsPreservationTest, NoFunctionModifiesInput) {
    const std::vector<double> original = {9.0, -1.5, 4.0, 2.25, 4.0, 7.0, 0.0};
    std::vector<double> values = original;

    statistics::mean(values);
    EXPECT_EQ(values, original) << "mean changed its input";
    statistics::median(values);
    EXPECT_EQ(values, original) << "median changed its input";
    statistics::variance(values);
    EXPECT_EQ(values, original) << "variance changed its input";
    statistics::standardDeviation(values);
    EXPECT_EQ(values, original) << "standardDeviation changed its input";
    statistics::summarize(values);
    EXPECT_EQ(values, original) << "summarize changed its input";
}

// Same check on the even-size reference set, in scrambled order.
TEST(StatisticsPreservationTest, EvenSizeScrambledInputUnchanged) {
    const std::vector<double> original = {9.0, 4.0, 2.0, 5.0, 7.0, 4.0, 5.0, 4.0};
    std::vector<double> values = original;
    const statistics::SummaryStatistics s = statistics::summarize(values);
    EXPECT_DOUBLE_EQ(s.median, 4.5);
    EXPECT_EQ(values, original);
}

// ===========================================================================
// Consistency between functions
// ===========================================================================

// summarize must agree with the individual functions, and sd must equal
// sqrt(variance).
TEST(StatisticsConsistencyTest, SummarizeAgreesWithIndividualFunctions) {
    const std::vector<double> values = {3.5, -2.0, 8.25, 0.75, 6.0, -4.5};
    const statistics::SummaryStatistics s = statistics::summarize(values);
    EXPECT_DOUBLE_EQ(s.mean, statistics::mean(values));
    EXPECT_DOUBLE_EQ(s.median, statistics::median(values));
    EXPECT_DOUBLE_EQ(s.variance, statistics::variance(values));
    EXPECT_DOUBLE_EQ(s.standardDeviation, statistics::standardDeviation(values));
    expectClose(s.standardDeviation * s.standardDeviation, s.variance);
    EXPECT_LE(s.min, s.median);
    EXPECT_LE(s.median, s.max);
    EXPECT_LE(s.min, s.mean);
    EXPECT_LE(s.mean, s.max);
}
