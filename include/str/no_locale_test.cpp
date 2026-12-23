// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <clocale>
#include <limits>
#include <str/no_locale.hpp>
#include <string>

namespace nl = str::no_locale;

namespace {

// Switch the C locale to one with a decimal comma for the duration of a test,
// as setlocale(LC_ALL, "") does on a Swedish or German host. False when the
// machine has none installed, in which case the test still checks the classic
// answers - it just cannot prove the locale is ignored.
class comma_locale {
 public:
  comma_locale() : saved_(std::setlocale(LC_ALL, nullptr)) {
    static const char *const candidates[] = {"sv_SE.UTF-8", "de_DE.UTF-8", "Swedish_Sweden.1252", "German_Germany.1252", "sv-SE", "de-DE"};
    for (const char *name : candidates) {
      if (std::setlocale(LC_ALL, name) != nullptr && std::localeconv()->decimal_point[0] == ',') {
        active_ = true;
        return;
      }
    }
    std::setlocale(LC_ALL, saved_.c_str());
  }
  ~comma_locale() { std::setlocale(LC_ALL, saved_.c_str()); }
  bool active() const { return active_; }

 private:
  std::string saved_;
  bool active_ = false;
};

}  // namespace

TEST(no_locale, ParseUnsigned) {
  unsigned long long v = 7;
  EXPECT_TRUE(nl::parse_unsigned("0", v));
  EXPECT_EQ(v, 0u);
  EXPECT_TRUE(nl::parse_unsigned("18446744073709551615", v));
  EXPECT_EQ(v, (std::numeric_limits<unsigned long long>::max)());
  v = 7;
  EXPECT_FALSE(nl::parse_unsigned("18446744073709551616", v));
  EXPECT_FALSE(nl::parse_unsigned("", v));
  EXPECT_FALSE(nl::parse_unsigned("+1", v));
  EXPECT_FALSE(nl::parse_unsigned(" 1", v));
  EXPECT_FALSE(nl::parse_unsigned("1.0", v));
  EXPECT_EQ(v, 7u);
}

TEST(no_locale, ParseInteger) {
  long long v = 7;
  EXPECT_TRUE(nl::parse_integer("-42", v));
  EXPECT_EQ(v, -42);
  EXPECT_TRUE(nl::parse_integer("+42", v));
  EXPECT_EQ(v, 42);
  EXPECT_TRUE(nl::parse_integer("9223372036854775807", v));
  EXPECT_EQ(v, (std::numeric_limits<long long>::max)());
  EXPECT_TRUE(nl::parse_integer("-9223372036854775808", v));
  EXPECT_EQ(v, (std::numeric_limits<long long>::min)());
  v = 7;
  EXPECT_FALSE(nl::parse_integer("9223372036854775808", v));
  EXPECT_FALSE(nl::parse_integer("-9223372036854775809", v));
  EXPECT_FALSE(nl::parse_integer("-", v));
  EXPECT_FALSE(nl::parse_integer("", v));
  EXPECT_FALSE(nl::parse_integer("1e3", v));
  EXPECT_EQ(v, 7);
}

TEST(no_locale, ParseDouble) {
  double v = 7;
  EXPECT_TRUE(nl::parse_double("1.5", v));
  EXPECT_DOUBLE_EQ(v, 1.5);
  EXPECT_TRUE(nl::parse_double("-2", v));
  EXPECT_DOUBLE_EQ(v, -2);
  EXPECT_TRUE(nl::parse_double(".5", v));
  EXPECT_DOUBLE_EQ(v, 0.5);
  EXPECT_TRUE(nl::parse_double("1e3", v));
  EXPECT_DOUBLE_EQ(v, 1000);
  v = 7;
  EXPECT_FALSE(nl::parse_double("", v));
  EXPECT_FALSE(nl::parse_double("1,5", v));
  EXPECT_FALSE(nl::parse_double(" 1.5", v));
  EXPECT_FALSE(nl::parse_double("1.5 ", v));
  EXPECT_FALSE(nl::parse_double("1.5GB", v));
  EXPECT_FALSE(nl::parse_double("1e999", v));
  EXPECT_FALSE(nl::parse_double("abc", v));
  EXPECT_EQ(v, 7);
}

TEST(no_locale, Fixed) {
  EXPECT_EQ(nl::fixed(25.191, 2), "25.19");
  EXPECT_EQ(nl::fixed(1.0, 2), "1.00");
  EXPECT_EQ(nl::fixed(1.0, -1), "1");
  EXPECT_EQ(nl::fixed(70.874, -1), "70.874");
  EXPECT_EQ(nl::fixed(0.0, -1), "0");
}

TEST(no_locale, Shortest) {
  EXPECT_EQ(nl::shortest(0.1), "0.1");
  EXPECT_EQ(nl::shortest(12592123904.0), "12592123904");
}

// The point of the namespace: the host locale changes none of the answers.
TEST(no_locale, IgnoresADecimalCommaLocale) {
  const comma_locale locale;
  if (!locale.active()) GTEST_SKIP() << "no decimal-comma locale installed";
  double v = 0;
  EXPECT_TRUE(nl::parse_double("1.5", v));
  EXPECT_DOUBLE_EQ(v, 1.5);
  EXPECT_FALSE(nl::parse_double("1,5", v));
  EXPECT_EQ(nl::fixed(1.5, 2), "1.50");
  EXPECT_EQ(nl::shortest(1.5), "1.5");
}

TEST(no_locale, Case) {
  EXPECT_EQ(nl::lower("ABC def"), "abc def");
  EXPECT_EQ(nl::upper("abc DEF gi"), "ABC DEF GI");
  // Bytes outside A-Z, UTF-8 included, are left alone.
  EXPECT_EQ(nl::lower("\xC3\x85SA"), "\xC3\x85sa");
  EXPECT_EQ(nl::capitalize("LINUX"), "Linux");
  EXPECT_EQ(nl::capitalize("memory usage"), "Memory usage");
  EXPECT_EQ(nl::capitalize(""), "");
  EXPECT_EQ(nl::capitalize("1abc"), "1abc");
}
