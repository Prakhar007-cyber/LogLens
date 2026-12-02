#include "loglens/log_entry.h"
#include "loglens/tokenizer.h"

#include <gtest/gtest.h>

using loglens::Level;
using loglens::Tokenizer;
using loglens::TokenizerOptions;
using V = std::vector<std::string>;

TEST(Tokenizer, SplitsOnWhitespaceAndPunctuation) {
    Tokenizer t;
    EXPECT_EQ(t.tokenize("GET /api/users 200 OK"), (V{"get", "api", "users", "200", "ok"}));
    EXPECT_EQ(t.tokenize("a,b;c(d)e"), (V{"a", "b", "c", "d", "e"}));
}

TEST(Tokenizer, LowercasesAscii) {
    Tokenizer t;
    EXPECT_EQ(t.tokenize("TimeOut ERROR"), (V{"timeout", "error"}));
}

TEST(Tokenizer, KeepsIdentifierCharactersInsideTerms) {
    Tokenizer t;
    EXPECT_EQ(t.tokenize("user-svc called db.query req_id=42"),
              (V{"user-svc", "called", "db.query", "req_id", "42"}));
}

TEST(Tokenizer, TrimsLeadingAndTrailingDotsAndDashes) {
    Tokenizer t;
    EXPECT_EQ(t.tokenize("done. --verbose ...x... -"), (V{"done", "verbose", "x"}));
}

TEST(Tokenizer, IpAddressesAndVersionsStayWhole) {
    Tokenizer t;
    EXPECT_EQ(t.tokenize("from 10.0.0.12 v1.2.3"), (V{"from", "10.0.0.12", "v1.2.3"}));
}

TEST(Tokenizer, EmptyAndSeparatorOnlyInput) {
    Tokenizer t;
    EXPECT_TRUE(t.tokenize("").empty());
    EXPECT_TRUE(t.tokenize("   \t\n !@#$%^&*() ").empty());
}

TEST(Tokenizer, NonAsciiBytesAreSeparators) {
    Tokenizer t;
    EXPECT_EQ(t.tokenize("caf\xC3\xA9 ok"), (V{"caf", "ok"}));
}

TEST(Tokenizer, RespectsLengthLimits) {
    Tokenizer t(TokenizerOptions{.min_length = 2, .max_length = 5});
    EXPECT_EQ(t.tokenize("a bb cccccc ddddd"), (V{"bb", "ddddd"}));
}

TEST(Tokenizer, KeepsDuplicates) {
    Tokenizer t;
    EXPECT_EQ(t.tokenize("x x X"), (V{"x", "x", "x"}));
}

TEST(Tokenizer, NormalizeSingleTerm) {
    Tokenizer t;
    EXPECT_EQ(t.normalize("TimeOut"), "timeout");
    EXPECT_EQ(t.normalize("  db.Query. "), "db.query");
    EXPECT_EQ(t.normalize("two words"), "");
    EXPECT_EQ(t.normalize("!!!"), "");
}

TEST(Level, RoundTripsAndAliases) {
    for (std::size_t i = 0; i < loglens::kLevelCount; ++i) {
        const auto lvl = static_cast<Level>(i);
        EXPECT_EQ(loglens::parse_level(loglens::to_string(lvl)), lvl);
    }
    EXPECT_EQ(loglens::parse_level("WARNING"), Level::Warn);
    EXPECT_EQ(loglens::parse_level("Error"), Level::Error);
    EXPECT_FALSE(loglens::parse_level("verbose").has_value());
}
