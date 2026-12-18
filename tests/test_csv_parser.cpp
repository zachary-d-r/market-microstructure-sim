// Unit tests for the CSV event parser (csv_parser.hpp).
//
// Format: a header line
//   sequence,event_type,order_id,side,order_type,price,quantity
// followed by one event per line, exactly 7 fields:
//   SUBMIT  all fields required
//   MODIFY  side and order_type must be empty; price and quantity required
//   CANCEL  only sequence, event_type and order_id; the rest must be empty
// Errors are reported as std::runtime_error. Row errors carry
// "line N", counting the header as line 1.
//
// The parser only checks that a row is READABLE. Whether an order makes
// sense (positive price, unique ID, increasing sequence) is left to
// OrderBook and ReplayEngine; the "separation of responsibilities" tests
// pin that down.
//
// Every test writes its own temporary file (binary mode, so line endings are
// exactly as written) and deletes it afterwards.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "order_book.hpp"
#include "replay_engine.hpp"
#include "csv_parser.hpp"
#include "types.hpp"

namespace {

const std::string kHeader = "sequence,event_type,order_id,side,order_type,price,quantity";

// IDs used by drain probes; far away from any ID a test uses.
constexpr OrderId kDrainBuyId  = 4'000'000'000u;
constexpr OrderId kDrainSellId = 4'000'000'001u;

class CsvParserTest : public ::testing::Test {
protected:
    std::vector<std::filesystem::path> created;

    void TearDown() override {
        for (const std::filesystem::path& p : created) {
            std::error_code ec;
            std::filesystem::remove(p, ec);
        }
    }

    // Unique path per test (and per call within a test).
    std::filesystem::path tempPath() {
        const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info();
        const std::string name = std::string("mmsim_csv_") + info->test_suite_name() + "_" +
                                 info->name() + "_" + std::to_string(created.size()) + ".csv";
        std::filesystem::path p = std::filesystem::temp_directory_path() / name;
        created.push_back(p);
        return p;
    }

    // Write `content` byte-for-byte and return the path as a string.
    std::string writeRaw(const std::string& content) {
        const std::filesystem::path p = tempPath();
        std::ofstream out(p, std::ios::binary);
        out << content;
        out.close();
        return p.string();
    }

    // Header + rows, each terminated by `eol`.
    std::string writeRows(const std::vector<std::string>& rows, const std::string& eol = "\n") {
        std::string content = kHeader + eol;
        for (const std::string& r : rows) {
            content += r + eol;
        }
        return writeRaw(content);
    }

    // Parse a single data row and return its event.
    Event parseOne(const std::string& row) {
        const std::vector<Event> events = parse(writeRows({row}));
        EXPECT_EQ(events.size(), 1u);
        return events.at(0);
    }

    // Expect parse() to throw, and the message to contain every fragment.
    void expectParseError(const std::string& path, const std::vector<std::string>& fragments) {
        try {
            parse(path);
            ADD_FAILURE() << "expected parse() to throw";
        } catch (const std::runtime_error& e) {
            const std::string message = e.what();
            for (const std::string& f : fragments) {
                EXPECT_NE(message.find(f), std::string::npos)
                    << "message \"" << message << "\" does not contain \"" << f << "\"";
            }
        } catch (const std::exception& e) {
            ADD_FAILURE() << "threw a non-runtime_error exception: " << e.what();
        }
    }

    // A single bad data row must be rejected with "line 2".
    void expectRowRejected(const std::string& row) {
        SCOPED_TRACE(::testing::Message() << "row: \"" << row << "\"");
        expectParseError(writeRows({row}), {"line 2"});
    }

    void expectRowAccepted(const std::string& row) {
        SCOPED_TRACE(::testing::Message() << "row: \"" << row << "\"");
        EXPECT_NO_THROW(parse(writeRows({row})));
    }
};

void expectEvent(const Event& e, SequenceNumber seq, EventType type, OrderId id, Side side,
                 OrderType orderType, Price price, Quantity qty) {
    EXPECT_EQ(e.sequenceNumber, seq);
    EXPECT_EQ(e.eventType, type);
    EXPECT_EQ(e.order.id, id);
    EXPECT_EQ(e.order.side, side);
    EXPECT_EQ(e.order.orderType, orderType);
    EXPECT_EQ(e.order.price, price);
    EXPECT_EQ(e.order.quantity, qty);
}

struct ExpectedTrade {
    OrderId  maker;
    OrderId  taker;
    Price    price;
    Quantity quantity;
    Side     takerSide;
};

void expectTrades(const std::vector<Trade>& actual, const std::vector<ExpectedTrade>& expected) {
    ASSERT_EQ(actual.size(), expected.size()) << "wrong number of trades";
    for (std::size_t i = 0; i < expected.size(); ++i) {
        SCOPED_TRACE(::testing::Message() << "trade #" << i);
        EXPECT_EQ(actual[i].makerOrderId, expected[i].maker);
        EXPECT_EQ(actual[i].takerOrderId, expected[i].taker);
        EXPECT_EQ(actual[i].price, expected[i].price);
        EXPECT_EQ(actual[i].quantity, expected[i].quantity);
        EXPECT_EQ(actual[i].takerSide, expected[i].takerSide);
    }
}

void expectSameTrades(const std::vector<Trade>& a, const std::vector<Trade>& b) {
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        SCOPED_TRACE(::testing::Message() << "trade #" << i);
        EXPECT_EQ(a[i].makerOrderId, b[i].makerOrderId);
        EXPECT_EQ(a[i].takerOrderId, b[i].takerOrderId);
        EXPECT_EQ(a[i].price, b[i].price);
        EXPECT_EQ(a[i].quantity, b[i].quantity);
        EXPECT_EQ(a[i].takerSide, b[i].takerSide);
    }
}

std::vector<Trade> drainAsks(OrderBook& book) {
    Order probe{};
    probe.id = kDrainBuyId;
    probe.price = std::numeric_limits<Price>::max();
    probe.quantity = std::numeric_limits<Quantity>::max();
    probe.side = Side::Buy;
    const std::vector<Trade> trades = book.submitOrder(probe).trades;
    book.cancelOrder(kDrainBuyId);
    return trades;
}

std::vector<Trade> drainBids(OrderBook& book) {
    Order probe{};
    probe.id = kDrainSellId;
    probe.price = 1;
    probe.quantity = std::numeric_limits<Quantity>::max();
    probe.side = Side::Sell;
    const std::vector<Trade> trades = book.submitOrder(probe).trades;
    book.cancelOrder(kDrainSellId);
    return trades;
}

}  // namespace

// ===========================================================================
// Valid input
// ===========================================================================

// SUBMIT for every side x order type combination; every field checked.
TEST_F(CsvParserTest, ParsesSubmitForAllSidesAndTypes) {
    const std::vector<Event> events = parse(writeRows({
        "1,SUBMIT,10,BUY,LIMIT,9900,5",
        "2,SUBMIT,11,SELL,LIMIT,10100,7",
        "3,SUBMIT,12,BUY,MARKET,0,3",
        "4,SUBMIT,13,SELL,MARKET,0,4",
    }));
    ASSERT_EQ(events.size(), 4u);
    expectEvent(events[0], 1, EventType::Submit, 10, Side::Buy,  OrderType::Limit,  9900,  5);
    expectEvent(events[1], 2, EventType::Submit, 11, Side::Sell, OrderType::Limit,  10100, 7);
    expectEvent(events[2], 3, EventType::Submit, 12, Side::Buy,  OrderType::Market, 0,     3);
    expectEvent(events[3], 4, EventType::Submit, 13, Side::Sell, OrderType::Market, 0,     4);
}

// MODIFY: price and quantity filled; side/type left at their
// value-initialised defaults (Buy, Limit), which ReplayEngine ignores.
TEST_F(CsvParserTest, ParsesModify) {
    const Event e = parseOne("7,MODIFY,42,,,9950,8");
    expectEvent(e, 7, EventType::Modify, 42, Side::Buy, OrderType::Limit, 9950, 8);
}

// CANCEL: only the ID matters; everything else value-initialised.
TEST_F(CsvParserTest, ParsesCancel) {
    const Event e = parseOne("8,CANCEL,42,,,,");
    expectEvent(e, 8, EventType::Cancel, 42, Side::Buy, OrderType::Limit, 0, 0);
}

// Several event types in one file, in file order.
TEST_F(CsvParserTest, ParsesMixedFileInOrder) {
    const std::vector<Event> events = parse(writeRows({
        "0,SUBMIT,1,BUY,LIMIT,9900,5",
        "1,SUBMIT,2,SELL,LIMIT,10100,5",
        "2,MODIFY,1,,,9950,4",
        "3,CANCEL,2,,,,",
        "4,SUBMIT,3,SELL,MARKET,0,2",
    }));
    ASSERT_EQ(events.size(), 5u);
    expectEvent(events[0], 0, EventType::Submit, 1, Side::Buy,  OrderType::Limit,  9900,  5);
    expectEvent(events[1], 1, EventType::Submit, 2, Side::Sell, OrderType::Limit,  10100, 5);
    expectEvent(events[2], 2, EventType::Modify, 1, Side::Buy,  OrderType::Limit,  9950,  4);
    expectEvent(events[3], 3, EventType::Cancel, 2, Side::Buy,  OrderType::Limit,  0,     0);
    expectEvent(events[4], 4, EventType::Submit, 3, Side::Sell, OrderType::Market, 0,     2);
}

// Order is the file's order, not sorted by sequence or anything else.
TEST_F(CsvParserTest, PreservesFileOrderForManyRows) {
    std::vector<std::string> rows;
    for (int i = 0; i < 500; ++i) {
        rows.push_back(std::to_string(1000 - i) + ",SUBMIT," + std::to_string(i + 1) +
                       ",BUY,LIMIT," + std::to_string(9000 + i) + ",1");
    }
    const std::vector<Event> events = parse(writeRows(rows));
    ASSERT_EQ(events.size(), 500u);
    for (std::size_t i = 0; i < events.size(); ++i) {
        EXPECT_EQ(events[i].sequenceNumber, static_cast<SequenceNumber>(1000 - i)) << "row " << i;
        EXPECT_EQ(events[i].order.id, static_cast<OrderId>(i + 1)) << "row " << i;
    }
}

// LF and CRLF files parse to the same events, including CANCEL rows whose
// last field is empty (the \r must not become part of that field).
TEST_F(CsvParserTest, HandlesLfAndCrlf) {
    const std::vector<std::string> rows = {
        "1,SUBMIT,1,BUY,LIMIT,9900,5",
        "2,MODIFY,1,,,9950,6",
        "3,CANCEL,1,,,,",
    };
    const std::vector<Event> lf   = parse(writeRows(rows, "\n"));
    const std::vector<Event> crlf = parse(writeRows(rows, "\r\n"));
    ASSERT_EQ(lf.size(), 3u);
    ASSERT_EQ(crlf.size(), 3u);
    for (std::size_t i = 0; i < 3; ++i) {
        SCOPED_TRACE(::testing::Message() << "row " << i);
        expectEvent(crlf[i], lf[i].sequenceNumber, lf[i].eventType, lf[i].order.id,
                    lf[i].order.side, lf[i].order.orderType, lf[i].order.price, lf[i].order.quantity);
    }
}

// The last row may have no newline at all.
TEST_F(CsvParserTest, HandlesFinalRowWithoutNewline) {
    const std::vector<Event> events = parse(writeRaw(
        kHeader + "\n1,SUBMIT,1,BUY,LIMIT,9900,5\n2,CANCEL,1,,,,"));
    ASSERT_EQ(events.size(), 2u);
    expectEvent(events[1], 2, EventType::Cancel, 1, Side::Buy, OrderType::Limit, 0, 0);

    const std::vector<Event> crlf = parse(writeRaw(
        kHeader + "\r\n1,SUBMIT,1,SELL,LIMIT,10100,3"));
    ASSERT_EQ(crlf.size(), 1u);
    expectEvent(crlf[0], 1, EventType::Submit, 1, Side::Sell, OrderType::Limit, 10100, 3);
}

// Trailing empty fields count: "1,CANCEL,5,,,," has 7 fields; one comma
// fewer is 6 fields and one more is 8.
TEST_F(CsvParserTest, CountsTrailingEmptyFields) {
    expectRowAccepted("1,CANCEL,5,,,,");
    expectRowRejected("1,CANCEL,5,,,");     // 6 fields
    expectRowRejected("1,CANCEL,5,,,,,");   // 8 fields
}

// splitRow() keeps empty fields in the middle and at the end.
TEST(CsvSplitRow, KeepsEmptyFields) {
    const std::vector<std::string> a = splitRow("1,CANCEL,5,,,,");
    ASSERT_EQ(a.size(), 7u);
    EXPECT_EQ(a[0], "1");
    EXPECT_EQ(a[1], "CANCEL");
    EXPECT_EQ(a[2], "5");
    for (std::size_t i = 3; i < 7; ++i) {
        EXPECT_EQ(a[i], "") << "field " << i;
    }
    const std::vector<std::string> b = splitRow("a,,b");
    ASSERT_EQ(b.size(), 3u);
    EXPECT_EQ(b[1], "");
    const std::vector<std::string> c = splitRow(",");
    EXPECT_EQ(c.size(), 2u);
}

// Boundary values of every integer type are accepted exactly.
TEST_F(CsvParserTest, AcceptsIntegerTypeLimits) {
    const std::string maxSeq   = std::to_string(std::numeric_limits<SequenceNumber>::max());
    const std::string maxId    = std::to_string(std::numeric_limits<OrderId>::max());
    const std::string maxPrice = std::to_string(std::numeric_limits<Price>::max());
    const std::string minPrice = std::to_string(std::numeric_limits<Price>::min());
    const std::string maxQty   = std::to_string(std::numeric_limits<Quantity>::max());
    const std::string minQty   = std::to_string(std::numeric_limits<Quantity>::min());

    const Event hi = parseOne(maxSeq + ",SUBMIT," + maxId + ",BUY,LIMIT," + maxPrice + "," + maxQty);
    expectEvent(hi, std::numeric_limits<SequenceNumber>::max(), EventType::Submit,
                std::numeric_limits<OrderId>::max(), Side::Buy, OrderType::Limit,
                std::numeric_limits<Price>::max(), std::numeric_limits<Quantity>::max());

    const Event lo = parseOne("0,SUBMIT,0,SELL,LIMIT," + minPrice + "," + minQty);
    expectEvent(lo, 0, EventType::Submit, 0, Side::Sell, OrderType::Limit,
                std::numeric_limits<Price>::min(), std::numeric_limits<Quantity>::min());
}

// ===========================================================================
// Invalid input: files and headers
// ===========================================================================

TEST_F(CsvParserTest, NonexistentFileThrows) {
    const std::filesystem::path missing = tempPath();   // never written
    expectParseError(missing.string(), {"Could not open"});
}

TEST_F(CsvParserTest, EmptyFileThrows) {
    expectParseError(writeRaw(""), {"header"});
}

// A header with no events is an error (nothing to replay).
TEST_F(CsvParserTest, HeaderOnlyFileThrows) {
    expectParseError(writeRaw(kHeader + "\n"), {"no events"});
    expectParseError(writeRaw(kHeader), {"no events"});
}

TEST_F(CsvParserTest, WrongHeaderThrows) {
    const std::vector<std::string> badHeaders = {
        "sequence,event_type,order_id,side,order_type,quantity,price",   // swapped columns
        "event_type,sequence,order_id,side,order_type,price,quantity",   // swapped columns
        "Sequence,event_type,order_id,side,order_type,price,quantity",   // capitalisation
        "sequence,event_type,order_id,side,order_type,price",            // missing column
        "sequence,event_type,order_id,side,order_type,price,quantity,x", // extra column
        "sequence, event_type,order_id,side,order_type,price,quantity",  // stray space
        "1,SUBMIT,1,BUY,LIMIT,9900,5",                                   // no header at all
    };
    for (const std::string& h : badHeaders) {
        SCOPED_TRACE(::testing::Message() << "header: \"" << h << "\"");
        expectParseError(writeRaw(h + "\n1,SUBMIT,1,BUY,LIMIT,9900,5\n"), {"header"});
    }
}

// ===========================================================================
// Invalid input: rows
// ===========================================================================

TEST_F(CsvParserTest, RejectsWrongFieldCount) {
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9900");          // 6
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9900,5,7");      // 8
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9900,5,");       // 8 (trailing comma)
    expectRowRejected("1");
}

// Required fields left empty.
TEST_F(CsvParserTest, RejectsMissingRequiredFields) {
    expectRowRejected(",SUBMIT,1,BUY,LIMIT,9900,5");         // sequence
    expectRowRejected("1,,1,BUY,LIMIT,9900,5");              // event type
    expectRowRejected("1,SUBMIT,,BUY,LIMIT,9900,5");         // order id
    expectRowRejected("1,SUBMIT,1,,LIMIT,9900,5");           // side
    expectRowRejected("1,SUBMIT,1,BUY,,9900,5");             // order type
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,,5");            // price
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9900,");         // quantity
    expectRowRejected("1,MODIFY,1,,,,5");                    // modify price
    expectRowRejected("1,MODIFY,1,,,9900,");                 // modify quantity
    expectRowRejected("1,CANCEL,,,,,");                      // cancel id
}

// Fields that must be empty for MODIFY and CANCEL.
TEST_F(CsvParserTest, RejectsNonEmptyUnusedFields) {
    expectRowRejected("1,MODIFY,1,BUY,,9900,5");
    expectRowRejected("1,MODIFY,1,,LIMIT,9900,5");
    expectRowRejected("1,CANCEL,1,BUY,,,");
    expectRowRejected("1,CANCEL,1,,LIMIT,,");
    expectRowRejected("1,CANCEL,1,,,9900,");
    expectRowRejected("1,CANCEL,1,,,,5");
    expectRowRejected("1,CANCEL,1,,,0,");     // even a zero is not "empty"
}

// Enum spellings are exact and upper case.
TEST_F(CsvParserTest, RejectsUnknownOrMiscasedEnums) {
    expectRowRejected("1,submit,1,BUY,LIMIT,9900,5");
    expectRowRejected("1,Submit,1,BUY,LIMIT,9900,5");
    expectRowRejected("1,ADD,1,BUY,LIMIT,9900,5");
    expectRowRejected("1,SUBMIT,1,buy,LIMIT,9900,5");
    expectRowRejected("1,SUBMIT,1,Sell,LIMIT,9900,5");
    expectRowRejected("1,SUBMIT,1,BID,LIMIT,9900,5");
    expectRowRejected("1,SUBMIT,1,BUY,limit,9900,5");
    expectRowRejected("1,SUBMIT,1,BUY,Market,0,5");
    expectRowRejected("1,SUBMIT,1,BUY,STOP,9900,5");
    expectRowRejected("1,SUBMIT,1, BUY,LIMIT,9900,5");      // leading space
    expectRowRejected("1,SUBMIT ,1,BUY,LIMIT,9900,5");      // trailing space
}

// Numbers that are not plain decimal integers.
TEST_F(CsvParserTest, RejectsMalformedNumbers) {
    for (const std::string& bad : std::vector<std::string>{
             "abc", "1.5", "1e3", "0x10", " 100", "100 ", "+100", "--5", "-"}) {
        SCOPED_TRACE(::testing::Message() << "price field: \"" << bad << "\"");
        expectRowRejected("1,SUBMIT,1,BUY,LIMIT," + bad + ",5");
    }
    expectRowRejected("x,SUBMIT,1,BUY,LIMIT,9900,5");        // sequence
    expectRowRejected("1,SUBMIT,id,BUY,LIMIT,9900,5");       // order id
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9900,five");     // quantity
}

// "100abc" must not be read as 100 (from_chars stops early; the parser has
// to check the whole field was consumed).
TEST_F(CsvParserTest, RejectsPartiallyNumericStrings) {
    expectRowRejected("100abc,SUBMIT,1,BUY,LIMIT,9900,5");
    expectRowRejected("1,SUBMIT,7x,BUY,LIMIT,9900,5");
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,100abc,5");
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9900,5abc");
    expectRowRejected("1,MODIFY,1,,,9900abc,5");
}

// One past each type's range, in both directions where signed.
TEST_F(CsvParserTest, RejectsOverflowAndUnderflowForEachType) {
    // SequenceNumber (uint64): max + 1
    expectRowRejected("18446744073709551616,SUBMIT,1,BUY,LIMIT,9900,5");
    // OrderId (uint32): max + 1
    expectRowRejected("1,SUBMIT,4294967296,BUY,LIMIT,9900,5");
    // Price (int64): max + 1 and min - 1
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9223372036854775808,5");
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,-9223372036854775809,5");
    // Quantity (int32): max + 1 and min - 1
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9900,2147483648");
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,9900,-2147483649");
    // Far out of range
    expectRowRejected("1,SUBMIT,1,BUY,LIMIT,99999999999999999999999999,5");
}

// Unsigned fields must not accept a minus sign (no wrap to a huge value).
TEST_F(CsvParserTest, RejectsNegativeUnsignedValues) {
    expectRowRejected("-1,SUBMIT,1,BUY,LIMIT,9900,5");      // sequence
    expectRowRejected("1,SUBMIT,-1,BUY,LIMIT,9900,5");      // order id
    expectRowRejected("1,CANCEL,-7,,,,");
    expectRowRejected("-0,SUBMIT,1,BUY,LIMIT,9900,5");
}

// Blank rows are errors, wherever they are, and report their own line.
TEST_F(CsvParserTest, RejectsBlankRows) {
    expectParseError(writeRaw(kHeader + "\n\n1,SUBMIT,1,BUY,LIMIT,9900,5\n"), {"line 2"});
    expectParseError(writeRaw(kHeader + "\n1,SUBMIT,1,BUY,LIMIT,9900,5\n\n2,CANCEL,1,,,,\n"),
                     {"line 3"});
    expectParseError(writeRaw(kHeader + "\r\n1,SUBMIT,1,BUY,LIMIT,9900,5\r\n\r\n"), {"line 3"});
    expectParseError(writeRaw(kHeader + "\n1,SUBMIT,1,BUY,LIMIT,9900,5\n\n"), {"line 3"});
}

// The reported line number is the bad row's own line (header = line 1),
// wherever the row is.
TEST_F(CsvParserTest, ErrorReportsCorrectLineNumber) {
    std::vector<std::string> rows;
    for (int i = 0; i < 40; ++i) {
        rows.push_back(std::to_string(i) + ",SUBMIT," + std::to_string(i + 1) + ",BUY,LIMIT,9900,1");
    }
    rows[0] = "0,SUBMIT,1,BUY,LIMIT,oops,1";
    expectParseError(writeRows(rows), {"line 2"});

    rows[0] = "0,SUBMIT,1,BUY,LIMIT,9900,1";
    rows[17] = "17,SUBMIT,18,BUY,LIMIT,9900";
    expectParseError(writeRows(rows), {"line 19"});

    rows[17] = "17,SUBMIT,18,BUY,LIMIT,9900,1";
    rows[39] = "39,CANCEL,40,SELL,,,";
    expectParseError(writeRows(rows, "\r\n"), {"line 41"});
}

// "line 1" must not be matched by "line 10", etc.: check the exact suffix.
TEST_F(CsvParserTest, LineNumberIsNotAPrefixMatch) {
    std::vector<std::string> rows;
    for (int i = 0; i < 12; ++i) {
        rows.push_back(std::to_string(i) + ",CANCEL," + std::to_string(i + 1) + ",,,,");
    }
    rows[10] = "10,CANCEL,11,BUY,,,";   // line 12
    expectParseError(writeRows(rows), {"line 12:"});
}

// ===========================================================================
// Separation of responsibilities: readable rows are parsed even when the
// order or stream is invalid. Validation belongs to OrderBook/ReplayEngine.
// ===========================================================================

TEST_F(CsvParserTest, ParsesReadableButInvalidOrders) {
    const std::vector<Event> events = parse(writeRows({
        "1,SUBMIT,1,BUY,LIMIT,-100,5",       // negative limit price
        "2,SUBMIT,2,SELL,LIMIT,0,5",         // zero limit price
        "3,SUBMIT,3,BUY,LIMIT,9900,0",       // zero quantity
        "4,SUBMIT,4,SELL,LIMIT,9900,-3",     // negative quantity
        "5,SUBMIT,5,BUY,MARKET,9900,5",      // market with a price
        "6,MODIFY,1,,,-1,0",                 // bad modify values
    }));
    ASSERT_EQ(events.size(), 6u);
    EXPECT_EQ(events[0].order.price, -100);
    EXPECT_EQ(events[1].order.price, 0);
    EXPECT_EQ(events[2].order.quantity, 0);
    EXPECT_EQ(events[3].order.quantity, -3);
    EXPECT_EQ(events[4].order.orderType, OrderType::Market);
    EXPECT_EQ(events[4].order.price, 9900);
    EXPECT_EQ(events[5].order.price, -1);
    EXPECT_EQ(events[5].order.quantity, 0);
}

TEST_F(CsvParserTest, PreservesDuplicateAndDecreasingSequenceNumbers) {
    const std::vector<Event> events = parse(writeRows({
        "5,SUBMIT,1,BUY,LIMIT,9900,5",
        "5,SUBMIT,2,BUY,LIMIT,9900,5",
        "3,SUBMIT,3,BUY,LIMIT,9900,5",
    }));
    ASSERT_EQ(events.size(), 3u);
    EXPECT_EQ(events[0].sequenceNumber, 5u);
    EXPECT_EQ(events[1].sequenceNumber, 5u);
    EXPECT_EQ(events[2].sequenceNumber, 3u);

    OrderBook book;
    ReplayEngine engine;
    EXPECT_FALSE(engine.replay(book, events).streamValidity);   // ReplayEngine's job
}

TEST_F(CsvParserTest, PreservesDuplicateOrderIds) {
    const std::vector<Event> events = parse(writeRows({
        "1,SUBMIT,7,BUY,LIMIT,9900,5",
        "2,SUBMIT,7,SELL,LIMIT,10100,5",
    }));
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[0].order.id, 7u);
    EXPECT_EQ(events[1].order.id, 7u);

    OrderBook book;
    ReplayEngine engine;
    const ReplayResult r = engine.replay(book, events);
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsAccepted, 1u);                            // OrderBook's job
}

// ===========================================================================
// Integration: CSV -> ReplayEngine -> OrderBook
// ===========================================================================

namespace {

const std::vector<std::string> kScenarioRows = {
    "0,SUBMIT,1,BUY,LIMIT,9900,5",
    "1,SUBMIT,2,BUY,LIMIT,9900,5",
    "2,SUBMIT,3,BUY,LIMIT,9800,5",
    "3,SUBMIT,4,SELL,LIMIT,10100,5",
    "4,SUBMIT,5,SELL,LIMIT,10200,5",
    "5,CANCEL,2,,,,",                       // bids 9900: [1]
    "7,MODIFY,3,,,9900,4",                  // bids 9900: [1, 3] (gap in seq is fine)
    "8,MODIFY,5,,,10100,5",                 // asks 10100: [4, 5]
    "9,SUBMIT,6,BUY,LIMIT,10100,7",         // takes 4 (5), 5 (2)
    "10,SUBMIT,7,SELL,MARKET,0,6",          // takes 1 (5), 3 (1)
    "11,CANCEL,99,,,,",                     // rejected: unknown id
    "12,SUBMIT,8,BUY,LIMIT,0,5",            // rejected: zero price
};

}  // namespace

TEST_F(CsvParserTest, ParsedFileReplaysToExpectedResult) {
    const std::vector<Event> events = parse(writeRows(kScenarioRows));
    ASSERT_EQ(events.size(), kScenarioRows.size());

    OrderBook book;
    ReplayEngine engine;
    const ReplayResult r = engine.replay(book, events);
    EXPECT_TRUE(r.streamValidity);
    EXPECT_EQ(r.eventsProcessed, 12u);
    EXPECT_EQ(r.eventsAccepted, 10u);
    expectTrades(r.trades, {{4, 6, 10100, 5, Side::Buy},
                            {5, 6, 10100, 2, Side::Buy},
                            {1, 7, 9900, 5, Side::Sell},
                            {3, 7, 9900, 1, Side::Sell}});

    EXPECT_EQ(book.bestBid(), std::optional<Price>{9900});
    EXPECT_EQ(book.bestAsk(), std::optional<Price>{10100});
    EXPECT_EQ(book.spread(), std::optional<Price>{200});
    ASSERT_TRUE(book.midprice().has_value());
    EXPECT_DOUBLE_EQ(book.midprice().value(), 10000.0);
    expectTrades(drainAsks(book), {{5, kDrainBuyId, 10100, 3, Side::Buy}});
    expectTrades(drainBids(book), {{3, kDrainSellId, 9900, 3, Side::Sell}});
}

// Same file parsed twice and replayed into two freshly constructed books:
// identical counters, trades and final books. CRLF copy must match too.
TEST_F(CsvParserTest, ParsedFileReplaysDeterministically) {
    const std::string lfPath   = writeRows(kScenarioRows, "\n");
    const std::string crlfPath = writeRows(kScenarioRows, "\r\n");

    OrderBook bookA;
    OrderBook bookB;
    OrderBook bookC;
    ReplayEngine engine;
    const ReplayResult a = engine.replay(bookA, parse(lfPath));
    const ReplayResult b = engine.replay(bookB, parse(lfPath));
    const ReplayResult c = engine.replay(bookC, parse(crlfPath));

    for (const ReplayResult* other : std::vector<const ReplayResult*>{&b, &c}) {
        EXPECT_EQ(other->streamValidity, a.streamValidity);
        EXPECT_EQ(other->eventsProcessed, a.eventsProcessed);
        EXPECT_EQ(other->eventsAccepted, a.eventsAccepted);
        expectSameTrades(other->trades, a.trades);
    }
    for (OrderBook* other : std::vector<OrderBook*>{&bookB, &bookC}) {
        EXPECT_EQ(other->bestBid(), bookA.bestBid());
        EXPECT_EQ(other->bestAsk(), bookA.bestAsk());
        EXPECT_EQ(other->spread(), bookA.spread());
        EXPECT_EQ(other->midprice(), bookA.midprice());
    }
    const std::vector<Trade> asksA = drainAsks(bookA);
    const std::vector<Trade> bidsA = drainBids(bookA);
    for (OrderBook* other : std::vector<OrderBook*>{&bookB, &bookC}) {
        expectSameTrades(drainAsks(*other), asksA);
        expectSameTrades(drainBids(*other), bidsA);
    }
}
