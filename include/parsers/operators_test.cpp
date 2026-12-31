// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <limits>
#include <list>
#include <parsers/helpers.hpp>
#include <parsers/operators.hpp>
#include <parsers/where/helpers.hpp>
#include <parsers/where/list_node.hpp>
#include <parsers/where/node.hpp>
#include <parsers/where/regex_guard.hpp>
#include <parsers/where/value_node.hpp>
#include <stdexcept>
#include <string>

using namespace parsers::where;

// ======================================================================
// Mock evaluation context
// ======================================================================

struct mock_evaluation_context final : evaluation_context_interface {
  std::string error_;
  std::string warn_;
  bool debug_enabled_ = false;

  bool has_error() const override { return !error_.empty(); }
  std::string get_error() const override { return error_; }
  void error(std::string msg) override { error_ += msg; }
  bool has_warn() const override { return !warn_.empty(); }
  std::string get_warn() const override { return warn_; }
  void warn(std::string msg) override { warn_ += msg; }
  void clear() override {
    error_.clear();
    warn_.clear();
  }
  void enable_debug(bool enable) override { debug_enabled_ = enable; }
  bool debug_enabled() override { return debug_enabled_; }
  std::string get_debug() const override { return ""; }
  void debug(object_match) override {}
};

// ======================================================================
// Mock object_converter
// ======================================================================

struct mock_object_converter final : object_converter_interface {
  std::string error_;
  std::string warn_;
  bool debug_enabled_ = false;

  bool has_error() const override { return !error_.empty(); }
  std::string get_error() const override { return error_; }
  void error(std::string msg) override { error_ += msg; }
  bool has_warn() const override { return !warn_.empty(); }
  std::string get_warn() const override { return warn_; }
  void warn(std::string msg) override { warn_ += msg; }
  void clear() override {
    error_.clear();
    warn_.clear();
  }
  void enable_debug(bool enable) override { debug_enabled_ = enable; }
  bool debug_enabled() override { return debug_enabled_; }
  std::string get_debug() const override { return ""; }
  void debug(object_match) override {}

  bool can_convert(value_type, value_type) override { return false; }
  bool can_convert(std::string, std::shared_ptr<any_node>, value_type) override { return false; }
  std::shared_ptr<binary_function_impl> create_converter(std::string, std::shared_ptr<any_node>, value_type) override { return nullptr; }
};

// ======================================================================
// Helpers
// ======================================================================

static evaluation_context make_context() { return std::make_shared<mock_evaluation_context>(); }

static node_type make_int(long long v) { return factory::create_int(v); }
static node_type make_float(double v) { return factory::create_float(v); }
static node_type make_string(const std::string &v) { return factory::create_string(v); }

static node_type make_int_list(std::initializer_list<long long> values) { return factory::create_list(std::list<long long>(values)); }

static node_type make_string_list(std::initializer_list<std::string> values) { return factory::create_list(std::list<std::string>(values)); }

static node_type make_float_list(std::initializer_list<double> values) { return factory::create_list(std::list<double>(values)); }

// Helper to evaluate a binary operator directly
static value_container eval_bin_op(operators op, node_type lhs, node_type rhs, evaluation_context ctx) {
  auto bin_op = op_factory::get_binary_operator(op, lhs, rhs);
  node_type result = bin_op->evaluate(ctx, lhs, rhs);
  return result->get_value(ctx, type_int);
}

// ======================================================================
// op_factory::get_binary_operator — returns non-null for all valid ops
// ======================================================================

TEST(OpFactory, GetBinaryOperatorReturnsNonNullForAllOps) {
  auto lhs = make_int(1);
  auto rhs = make_int(2);
  EXPECT_NE(op_factory::get_binary_operator(op_eq, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_ne, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_gt, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_lt, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_ge, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_le, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_and, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_or, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_like, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_not_like, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_regexp, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_not_regexp, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_in, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_nin, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_binand, lhs, rhs), nullptr);
  EXPECT_NE(op_factory::get_binary_operator(op_binor, lhs, rhs), nullptr);
}

// ======================================================================
// op_factory::is_binary_function
// ======================================================================

TEST(OpFactory, IsBinaryFunctionConvert) { EXPECT_TRUE(op_factory::is_binary_function("convert")); }

TEST(OpFactory, IsBinaryFunctionAutoConvert) { EXPECT_TRUE(op_factory::is_binary_function("auto_convert")); }

TEST(OpFactory, IsBinaryFunctionNeg) { EXPECT_TRUE(op_factory::is_binary_function("neg")); }

TEST(OpFactory, IsBinaryFunctionUnknown) {
  EXPECT_FALSE(op_factory::is_binary_function("unknown_function"));
  EXPECT_FALSE(op_factory::is_binary_function(""));
}

// ======================================================================
// op_factory::get_binary_function
// ======================================================================

TEST(OpFactory, GetBinaryFunctionConvertReturnsNonNull) {
  auto ctx = make_context();
  auto subject = make_int(42);
  auto fun = op_factory::get_binary_function(ctx, "convert", subject);
  EXPECT_NE(fun, nullptr);
}

TEST(OpFactory, GetBinaryFunctionNegReturnsNonNull) {
  auto ctx = make_context();
  auto subject = make_int(42);
  auto fun = op_factory::get_binary_function(ctx, "neg", subject);
  EXPECT_NE(fun, nullptr);
}

// ======================================================================
// op_factory::get_unary_operator
// ======================================================================

TEST(OpFactory, GetUnaryOperatorNotReturnsNonNull) {
  auto un_op = op_factory::get_unary_operator(op_not);
  EXPECT_NE(un_op, nullptr);
}

// ======================================================================
// operator_eq — integer
// ======================================================================

TEST(OperatorEq, IntEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_int(42), make_int(42), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorEq, IntNotEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_int(42), make_int(99), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorEq, IntZeroEqualsZero) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_int(0), make_int(0), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorEq, IntNegativeEquals) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_int(-5), make_int(-5), ctx);
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// operator_eq — float
// ======================================================================

TEST(OperatorEq, FloatEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_float(3.14), make_float(3.14), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorEq, FloatNotEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_float(3.14), make_float(2.71), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_eq — string
// ======================================================================

TEST(OperatorEq, StringEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_string("hello"), make_string("hello"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorEq, StringNotEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_string("hello"), make_string("world"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorEq, StringEmptyEquals) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_string(""), make_string(""), ctx);
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// operator_ne — integer
// ======================================================================

TEST(OperatorNe, IntNotEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ne, make_int(1), make_int(2), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNe, IntEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ne, make_int(5), make_int(5), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_ne — float
// ======================================================================

TEST(OperatorNe, FloatNotEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ne, make_float(1.0), make_float(2.0), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNe, FloatEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ne, make_float(3.0), make_float(3.0), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_ne — string
// ======================================================================

TEST(OperatorNe, StringNotEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ne, make_string("abc"), make_string("def"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNe, StringEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ne, make_string("abc"), make_string("abc"), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_gt — integer
// ======================================================================

TEST(OperatorGt, IntGreaterReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_int(10), make_int(5), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGt, IntEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_int(5), make_int(5), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorGt, IntLessReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_int(3), make_int(7), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_gt — float
// ======================================================================

TEST(OperatorGt, FloatGreaterReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_float(3.14), make_float(2.71), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGt, FloatEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_float(2.5), make_float(2.5), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_gt — string
// ======================================================================

TEST(OperatorGt, StringGreaterReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_string("b"), make_string("a"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGt, StringLessReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_string("a"), make_string("b"), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_lt — integer
// ======================================================================

TEST(OperatorLt, IntLessReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_int(3), make_int(7), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLt, IntEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_int(5), make_int(5), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorLt, IntGreaterReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_int(7), make_int(3), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_lt — float
// ======================================================================

TEST(OperatorLt, FloatLessReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_float(1.5), make_float(2.5), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLt, FloatEqualReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_float(2.5), make_float(2.5), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_lt — string
// ======================================================================

TEST(OperatorLt, StringLessReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_string("a"), make_string("b"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLt, StringGreaterReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_string("b"), make_string("a"), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_le — integer
// ======================================================================

TEST(OperatorLe, IntLessReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_int(3), make_int(5), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLe, IntEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_int(5), make_int(5), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLe, IntGreaterReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_int(7), make_int(5), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_le — float
// ======================================================================

TEST(OperatorLe, FloatLessReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_float(1.0), make_float(2.0), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLe, FloatEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_float(2.0), make_float(2.0), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLe, FloatGreaterReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_float(3.0), make_float(2.0), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_le — string
// ======================================================================

TEST(OperatorLe, StringLessReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_string("a"), make_string("b"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLe, StringEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_string("a"), make_string("a"), ctx);
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// operator_ge — integer
// ======================================================================

TEST(OperatorGe, IntGreaterReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_int(7), make_int(5), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGe, IntEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_int(5), make_int(5), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGe, IntLessReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_int(3), make_int(5), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_ge — float
// ======================================================================

TEST(OperatorGe, FloatGreaterReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_float(3.0), make_float(2.0), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGe, FloatEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_float(2.0), make_float(2.0), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGe, FloatLessReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_float(1.0), make_float(2.0), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_ge — string
// ======================================================================

TEST(OperatorGe, StringGreaterReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_string("b"), make_string("a"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGe, StringEqualReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_string("a"), make_string("a"), ctx);
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// operator_and — integer
// ======================================================================

TEST(OperatorAnd, TrueTrueReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_and, make_int(1), make_int(1), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorAnd, TrueFalseReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_and, make_int(1), make_int(0), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorAnd, FalseTrueReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_and, make_int(0), make_int(1), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorAnd, FalseFalseReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_and, make_int(0), make_int(0), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorAnd, ShortCircuitOnFalseLeft) {
  auto ctx = make_context();
  // When left is false (0) and not unsure, should short-circuit
  auto result = eval_bin_op(op_and, make_int(0), make_int(1), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_or — integer
// ======================================================================

TEST(OperatorOr, TrueTrueReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_or, make_int(1), make_int(1), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorOr, TrueFalseReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_or, make_int(1), make_int(0), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorOr, FalseTrueReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_or, make_int(0), make_int(1), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorOr, FalseFalseReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_or, make_int(0), make_int(0), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorOr, ShortCircuitOnTrueLeft) {
  auto ctx = make_context();
  // When left is true (1) and not unsure, should short-circuit
  auto result = eval_bin_op(op_or, make_int(1), make_int(0), ctx);
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// operator_like — string matching
// ======================================================================

TEST(OperatorLike, SubstringMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_string("hello world"), make_string("world"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLike, NoMatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_string("hello world"), make_string("xyz"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorLike, CaseInsensitiveMatch) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_string("Hello World"), make_string("hello"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLike, BothEmptyReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_string(""), make_string(""), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLike, LeftEmptyRightNotReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_string(""), make_string("abc"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorLike, LeftNotEmptyRightEmptyReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_string("hello"), make_string(""), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorLike, SmallerSearchInLarger) {
  // When s1.size() <= s2.size(), it checks s2.find(s1)
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_string("he"), make_string("hello"), ctx);
  EXPECT_TRUE(result.is_true());
}

// like on int — pattern is matched against the textual representation of the int,
// so e.g. `cpu like "8"` matches 8, 80, 800, 18, ...
TEST(OperatorLike, IntExactDigitMatches) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_int(80), make_string("80"), ctx);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorLike, IntSubstringDigitMatches) {
  auto ctx = make_context();
  // "8" is a substring of "180"
  auto result = eval_bin_op(op_like, make_int(180), make_string("8"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLike, IntNoMatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_int(42), make_string("9"), ctx);
  EXPECT_FALSE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorLike, FloatSubstringMatches) {
  auto ctx = make_context();
  // 3.14 -> "3.14" contains "14"
  auto result = eval_bin_op(op_like, make_float(3.14), make_string("14"), ctx);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorLike, FloatNoMatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_like, make_float(3.14), make_string("99"), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_not_like — string matching
// ======================================================================

TEST(OperatorNotLike, SubstringMatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_string("hello world"), make_string("world"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorNotLike, NoMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_string("hello world"), make_string("xyz"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNotLike, BothEmptyReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_string(""), make_string(""), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorNotLike, LeftEmptyRightNotReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_string(""), make_string("abc"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNotLike, CaseInsensitiveNoMatch) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_string("Hello World"), make_string("xyz"), ctx);
  EXPECT_TRUE(result.is_true());
}

// not_like on int / float — pattern is matched against the textual representation
TEST(OperatorNotLike, IntMatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_int(180), make_string("8"), ctx);
  EXPECT_FALSE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorNotLike, IntNoMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_int(42), make_string("9"), ctx);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorNotLike, FloatMatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_float(3.14), make_string("14"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorNotLike, FloatNoMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_like, make_float(3.14), make_string("99"), ctx);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

// ======================================================================
// operator_regexp — regex matching
// ======================================================================

TEST(OperatorRegexp, SimpleMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_regexp, make_string("hello"), make_string("hello"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorRegexp, RegexPatternMatch) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_regexp, make_string("hello123"), make_string("hello\\d+"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorRegexp, RegexPatternNoMatch) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_regexp, make_string("hello"), make_string("world"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorRegexp, RegexWildcard) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_regexp, make_string("abc123"), make_string(".*123"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorRegexp, InvalidRegexReturnsError) {
  auto ctx = make_context();
  auto bin_op = op_factory::get_binary_operator(op_regexp, make_string("test"), make_string("[invalid"));
  auto result = bin_op->evaluate(ctx, make_string("test"), make_string("[invalid"));
  EXPECT_TRUE(ctx->has_error());
}

// regexp on int / float — pattern is matched against the textual representation
TEST(OperatorRegexp, IntExactMatch) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_regexp, make_int(80), make_string("80"), ctx);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorRegexp, IntPatternMatch) {
  auto ctx = make_context();
  // 180 -> "180" matches "1.*"
  auto result = eval_bin_op(op_regexp, make_int(180), make_string("1.*"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorRegexp, IntPatternNoMatch) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_regexp, make_int(42), make_string("9.*"), ctx);
  EXPECT_FALSE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorRegexp, FloatPatternMatch) {
  auto ctx = make_context();
  // 3.14 -> "3.14" matches "3\..*"
  auto result = eval_bin_op(op_regexp, make_float(3.14), make_string("3\\..*"), ctx);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorRegexp, FloatPatternNoMatch) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_regexp, make_float(3.14), make_string("9.*"), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_regexp — resource limits
// ======================================================================
//
// Both halves of a `=~` are untrusted: the pattern comes from a filter,
// warning or critical argument, and the subject is whatever the check is
// looking at, which a local unprivileged user can usually plant. See
// parsers/where/regex_guard.hpp.

// Restores whatever budget the rest of the suite runs with, so a test that
// spends it cannot leak into the next one.
class RegexBudget : public ::testing::Test {
 protected:
  void SetUp() override {
    saved_ = parsers::where::get_regex_budget_ms();
    parsers::where::reset_regex_budget();
  }
  void TearDown() override {
    parsers::where::set_regex_budget_ms(saved_);
    parsers::where::reset_regex_budget();
  }
  unsigned long saved_ = 0;
};

TEST_F(RegexBudget, CatastrophicBacktrackingIsReportedAsCostNotSyntax) {
  auto ctx = make_context();
  // Boost.Regex gives up on this at its state-count ceiling. Which exception
  // it uses to say so depends on the version - a bare std::runtime_error on
  // Boost 1.75 (Rocky 9), a regex_error carrying error_complexity on newer
  // ones - and it used to be reported differently in each case, one of them as
  // a problem with the pattern or the data. Both are the same refusal, so both
  // have to read as one: a cost, in a pattern that is perfectly well formed.
  const std::string subject(10000, 'a');
  const auto result = eval_bin_op(op_regexp, make_string(subject + "!"), make_string("(a+)+$"), ctx);
  EXPECT_FALSE(result.is_true());
  ASSERT_TRUE(ctx->has_error());
  EXPECT_NE(ctx->get_error().find("too expensive"), std::string::npos) << ctx->get_error();
}

TEST_F(RegexBudget, AnExhaustedBudgetRefusesFurtherMatches) {
  auto ctx = make_context();
  // A filter is evaluated once per record, so the per-match ceiling is not the
  // interesting bound - the per-check total is. Spend it, then check that the
  // next record is refused rather than costing another second.
  parsers::where::set_regex_budget_ms(1);
  const std::string subject(10000, 'a');
  eval_bin_op(op_regexp, make_string(subject + "!"), make_string("(a+)+$"), ctx);
  ASSERT_TRUE(parsers::where::regex_budget_exhausted()) << "the first match should have spent a 1ms budget";

  auto ctx2 = make_context();
  const auto result = eval_bin_op(op_regexp, make_string("hello"), make_string("hello"), ctx2);
  EXPECT_FALSE(result.is_true()) << "refused, so unsure-false rather than a verdict";
  ASSERT_TRUE(ctx2->has_error());
  EXPECT_NE(ctx2->get_error().find("gave up"), std::string::npos) << ctx2->get_error();
}

TEST_F(RegexBudget, ResetOpensAFreshBudget) {
  auto ctx = make_context();
  parsers::where::set_regex_budget_ms(1);
  const std::string subject(10000, 'a');
  eval_bin_op(op_regexp, make_string(subject + "!"), make_string("(a+)+$"), ctx);
  ASSERT_TRUE(parsers::where::regex_budget_exhausted());

  // What modern_filter::start_match() does for every check: one pathological
  // filter costs its own check and no other.
  parsers::where::set_regex_budget_ms(30000);
  parsers::where::reset_regex_budget();
  EXPECT_FALSE(parsers::where::regex_budget_exhausted());
  auto ctx2 = make_context();
  const auto result = eval_bin_op(op_regexp, make_string("hello"), make_string("hello"), ctx2);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx2->has_error());
}

TEST_F(RegexBudget, AnOversizedSubjectIsRefusedNotTruncated) {
  auto ctx = make_context();
  // Truncating would silently turn a non-match into a match, or the other way
  // round, with nothing to show for it.
  const std::string subject(parsers::where::max_regex_subject_bytes() + 1, 'x');
  const auto result = eval_bin_op(op_regexp, make_string(subject), make_string("x*"), ctx);
  EXPECT_FALSE(result.is_true());
  ASSERT_TRUE(ctx->has_error());
  EXPECT_NE(ctx->get_error().find("Refusing to match"), std::string::npos) << ctx->get_error();
}

TEST_F(RegexBudget, AnInvalidPatternIsStillReportedAsSyntax) {
  // The complexity path must not swallow the ordinary "your filter did not
  // compile" case.
  auto ctx = make_context();
  auto bin_op = op_factory::get_binary_operator(op_regexp, make_string("test"), make_string("[invalid"));
  bin_op->evaluate(ctx, make_string("test"), make_string("[invalid"));
  ASSERT_TRUE(ctx->has_error());
  EXPECT_NE(ctx->get_error().find("Invalid syntax"), std::string::npos) << ctx->get_error();
}

TEST_F(RegexBudget, TheCompiledPatternCacheDoesNotChangeVerdicts) {
  // Patterns are cached per thread, and the cache is small enough to evict.
  // Cycling through more patterns than it holds, twice, must give the same
  // answers both times.
  for (int pass = 0; pass < 2; ++pass) {
    for (int i = 0; i < 40; ++i) {
      auto ctx = make_context();
      const std::string pattern = "value" + std::to_string(i) + ".*";
      const auto hit = eval_bin_op(op_regexp, make_string("value" + std::to_string(i) + "-x"), make_string(pattern), ctx);
      EXPECT_TRUE(hit.is_true()) << "pass " << pass << " i " << i;
      const auto miss = eval_bin_op(op_regexp, make_string("other"), make_string(pattern), ctx);
      EXPECT_FALSE(miss.is_true()) << "pass " << pass << " i " << i;
      EXPECT_FALSE(ctx->has_error());
    }
  }
}

// ======================================================================
// operator_not_regexp — negated regex matching
// ======================================================================

TEST(OperatorNotRegexp, MatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_regexp, make_string("hello"), make_string("hello"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorNotRegexp, NoMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_regexp, make_string("hello"), make_string("world"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNotRegexp, RegexPatternNoMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_regexp, make_string("hello"), make_string("\\d+"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNotRegexp, InvalidRegexReturnsError) {
  auto ctx = make_context();
  auto bin_op = op_factory::get_binary_operator(op_not_regexp, make_string("test"), make_string("[invalid"));
  auto result = bin_op->evaluate(ctx, make_string("test"), make_string("[invalid"));
  EXPECT_TRUE(ctx->has_error());
}

// not_regexp on int / float — pattern is matched against the textual representation
TEST(OperatorNotRegexp, IntMatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_regexp, make_int(80), make_string("80"), ctx);
  EXPECT_FALSE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorNotRegexp, IntNoMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_regexp, make_int(42), make_string("9.*"), ctx);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

TEST(OperatorNotRegexp, FloatMatchReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_regexp, make_float(3.14), make_string("3\\..*"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorNotRegexp, FloatNoMatchReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_regexp, make_float(3.14), make_string("9.*"), ctx);
  EXPECT_TRUE(result.is_true());
  EXPECT_FALSE(ctx->has_error());
}

// ======================================================================
// operator_in — integer list
// ======================================================================

TEST(OperatorIn, IntFoundInListReturnsTrue) {
  auto ctx = make_context();
  auto lhs = make_int(2);
  auto rhs = make_int_list({1, 2, 3});
  auto bin_op = op_factory::get_binary_operator(op_in, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_TRUE(result->get_value(ctx, type_int).is_true());
}

TEST(OperatorIn, IntNotFoundInListReturnsFalse) {
  auto ctx = make_context();
  auto lhs = make_int(5);
  auto rhs = make_int_list({1, 2, 3});
  auto bin_op = op_factory::get_binary_operator(op_in, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_FALSE(result->get_value(ctx, type_int).is_true());
}

// ======================================================================
// operator_in — string list
// ======================================================================

TEST(OperatorIn, StringFoundInListReturnsTrue) {
  auto ctx = make_context();
  auto lhs = make_string("hello");
  auto rhs = make_string_list({"hello", "world"});
  auto bin_op = op_factory::get_binary_operator(op_in, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_TRUE(result->get_value(ctx, type_int).is_true());
}

TEST(OperatorIn, StringNotFoundInListReturnsFalse) {
  auto ctx = make_context();
  auto lhs = make_string("xyz");
  auto rhs = make_string_list({"hello", "world"});
  auto bin_op = op_factory::get_binary_operator(op_in, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_FALSE(result->get_value(ctx, type_int).is_true());
}

// ======================================================================
// operator_in — float list
// ======================================================================

TEST(OperatorIn, FloatFoundInListReturnsTrue) {
  auto ctx = make_context();
  auto lhs = make_float(2.5);
  auto rhs = make_float_list({1.0, 2.5, 3.0});
  auto bin_op = op_factory::get_binary_operator(op_in, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_TRUE(result->get_value(ctx, type_int).is_true());
}

TEST(OperatorIn, FloatNotFoundInListReturnsFalse) {
  auto ctx = make_context();
  auto lhs = make_float(4.0);
  auto rhs = make_float_list({1.0, 2.5, 3.0});
  auto bin_op = op_factory::get_binary_operator(op_in, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_FALSE(result->get_value(ctx, type_int).is_true());
}

// ======================================================================
// operator_not_in — integer list
// ======================================================================

TEST(OperatorNotIn, IntNotInListReturnsTrue) {
  auto ctx = make_context();
  auto lhs = make_int(5);
  auto rhs = make_int_list({1, 2, 3});
  auto bin_op = op_factory::get_binary_operator(op_nin, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_TRUE(result->get_value(ctx, type_int).is_true());
}

TEST(OperatorNotIn, IntInListReturnsFalse) {
  auto ctx = make_context();
  auto lhs = make_int(2);
  auto rhs = make_int_list({1, 2, 3});
  auto bin_op = op_factory::get_binary_operator(op_nin, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_FALSE(result->get_value(ctx, type_int).is_true());
}

// ======================================================================
// operator_not_in — string list
// ======================================================================

TEST(OperatorNotIn, StringNotInListReturnsTrue) {
  auto ctx = make_context();
  auto lhs = make_string("xyz");
  auto rhs = make_string_list({"hello", "world"});
  auto bin_op = op_factory::get_binary_operator(op_nin, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_TRUE(result->get_value(ctx, type_int).is_true());
}

TEST(OperatorNotIn, StringInListReturnsFalse) {
  auto ctx = make_context();
  auto lhs = make_string("hello");
  auto rhs = make_string_list({"hello", "world"});
  auto bin_op = op_factory::get_binary_operator(op_nin, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_FALSE(result->get_value(ctx, type_int).is_true());
}

// ======================================================================
// operator_not_in — float list
// ======================================================================

TEST(OperatorNotIn, FloatNotInListReturnsTrue) {
  auto ctx = make_context();
  auto lhs = make_float(4.0);
  auto rhs = make_float_list({1.0, 2.5, 3.0});
  auto bin_op = op_factory::get_binary_operator(op_nin, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_TRUE(result->get_value(ctx, type_int).is_true());
}

TEST(OperatorNotIn, FloatInListReturnsFalse) {
  auto ctx = make_context();
  auto lhs = make_float(2.5);
  auto rhs = make_float_list({1.0, 2.5, 3.0});
  auto bin_op = op_factory::get_binary_operator(op_nin, lhs, rhs);
  auto result = bin_op->evaluate(ctx, lhs, rhs);
  EXPECT_FALSE(result->get_value(ctx, type_int).is_true());
}

// ======================================================================
// operator_not (unary) — via op_factory
// ======================================================================

TEST(OperatorNot, NotOnBoolTrueReturnsFalse) {
  auto ctx = make_context();
  auto subject = make_int(1);
  subject->set_type(type_bool);
  auto un_op = op_factory::get_unary_operator(op_not);
  auto result = un_op->evaluate(ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), 0);
}

TEST(OperatorNot, NotOnBoolFalseReturnsTrue) {
  auto ctx = make_context();
  auto subject = make_int(0);
  subject->set_type(type_bool);
  auto un_op = op_factory::get_unary_operator(op_not);
  auto result = un_op->evaluate(ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), 1);
}

TEST(OperatorNot, NotOnIntNegates) {
  auto ctx = make_context();
  auto subject = make_int(42);
  auto un_op = op_factory::get_unary_operator(op_not);
  auto result = un_op->evaluate(ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), -42);
}

TEST(OperatorNot, NotOnNegativeInt) {
  auto ctx = make_context();
  auto subject = make_int(-10);
  auto un_op = op_factory::get_unary_operator(op_not);
  auto result = un_op->evaluate(ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), 10);
}

TEST(OperatorNot, NotOnZero) {
  auto ctx = make_context();
  auto subject = make_int(0);
  auto un_op = op_factory::get_unary_operator(op_not);
  auto result = un_op->evaluate(ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), 0);
}

// ======================================================================
// function_convert — via op_factory::get_binary_function
// ======================================================================

TEST(FunctionConvert, ConvertFloatToIntRounds) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_float(3.7));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_int, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 4);
}

TEST(FunctionConvert, ConvertFloatToIntRoundsDown) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_float(3.2));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_int, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 3);
}

TEST(FunctionConvert, ConvertIntToFloat) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(42));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_float, ctx, list);
  EXPECT_DOUBLE_EQ(result->get_float_value(ctx), 42.0);
}

TEST(FunctionConvert, ConvertNoArgumentsReturnsError) {
  auto ctx = make_context();
  auto list = factory::create_list();
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_int, ctx, list);
  EXPECT_TRUE(ctx->has_error());
}

TEST(FunctionConvert, ConvertTimeSSeconds) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(60));
  list->push_back(make_string("s"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_date, ctx, list);
  // The result should be now + 60 seconds
  EXPECT_GT(result->get_int_value(ctx), 0);
}

TEST(FunctionConvert, ConvertTimeMMinutes) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(5));
  list->push_back(make_string("m"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_date, ctx, list);
  EXPECT_GT(result->get_int_value(ctx), 0);
}

TEST(FunctionConvert, ConvertTimeHHours) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(2));
  list->push_back(make_string("h"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_date, ctx, list);
  EXPECT_GT(result->get_int_value(ctx), 0);
}

TEST(FunctionConvert, ConvertTimeDDays) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(1));
  list->push_back(make_string("d"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_date, ctx, list);
  EXPECT_GT(result->get_int_value(ctx), 0);
}

TEST(FunctionConvert, ConvertTimeWWeeks) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(1));
  list->push_back(make_string("w"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_date, ctx, list);
  EXPECT_GT(result->get_int_value(ctx), 0);
}

TEST(FunctionConvert, ConvertSizeBytes) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(100));
  list->push_back(make_string("b"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_size, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 100);
}

TEST(FunctionConvert, ConvertSizeKilobytes) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(1));
  list->push_back(make_string("k"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_size, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 1024);
}

TEST(FunctionConvert, ConvertSizeMegabytes) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(1));
  list->push_back(make_string("M"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_size, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 1024 * 1024);
}

TEST(FunctionConvert, ConvertSizeGigabytes) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(1));
  list->push_back(make_string("G"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_size, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 1024LL * 1024 * 1024);
}

TEST(FunctionConvert, ConvertSizeTerabytes) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(1));
  list->push_back(make_string("T"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_size, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 1024LL * 1024 * 1024 * 1024);
}

TEST(FunctionConvert, ConvertSizeFractionalGigabytesScalesBeforeRounding) {
  // 1.5g is 1610612736 bytes; the old int-first path truncated the count to
  // 1 before scaling and produced 1073741824.
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_float(1.5));
  list->push_back(make_string("g"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_size, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 1610612736LL);
  EXPECT_FALSE(ctx->has_error());
}

TEST(FunctionConvert, ConvertSizeWholeFloatMatchesIntPath) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_float(2.0));
  list->push_back(make_string("g"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_size, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 2LL * 1024 * 1024 * 1024);
}

TEST(FunctionConvert, ConvertTimeFractionalHoursScalesBeforeRounding) {
  // 2.5h is 9000 seconds from now; the old int-first path truncated to 2h.
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_float(2.5));
  list->push_back(make_string("h"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  const long long before = parsers::where::constants::get_now();
  auto result = fun->evaluate(type_date, ctx, list);
  const long long after = parsers::where::constants::get_now();
  const long long value = result->get_int_value(ctx);
  EXPECT_GE(value, before + 9000);
  EXPECT_LE(value, after + 9000);
  EXPECT_FALSE(ctx->has_error());
}

TEST(FunctionConvert, ConvertPlainNodeUsesTheNodeItself) {
  // A convert node wrapped around a plain (non-list) node — the shape
  // add_convert_node produces around a variable — converts that node instead
  // of failing with "no arguments".
  auto ctx = make_context();
  auto subject = make_float(3.7);
  auto fun = op_factory::get_binary_function(ctx, "convert", subject);
  auto result = fun->evaluate(type_int, ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), 4);
  EXPECT_FALSE(ctx->has_error());
}

TEST(FunctionConvert, ConvertUnknownTypeWithUnitReturnsError) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(100));
  list->push_back(make_string("x"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_string, ctx, list);
  EXPECT_TRUE(ctx->has_error());
}

TEST(FunctionConvert, ConvertSizeOverflowThrowsInsteadOfWrapping) {
  // 9000000t is ~9.9e18 bytes, past LLONG_MAX: signed overflow used to be
  // computed (undefined behaviour). It is now rejected as out of range,
  // which parser::evaluate reports as an evaluation error.
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_string("9000000"));
  list->push_back(make_string("t"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  EXPECT_THROW(fun->evaluate(type_size, ctx, list), std::out_of_range);
}

TEST(FunctionConvert, ConvertSizeLargestFittingValueStillConverts) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(8388607));  // 8388607 TiB = 2^63 - 2^40
  list->push_back(make_string("t"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  auto result = fun->evaluate(type_size, ctx, list);
  EXPECT_EQ(result->get_int_value(ctx), 8388607LL * 1024 * 1024 * 1024 * 1024);
}

TEST(FunctionConvert, ConvertTimeOverflowThrowsInsteadOfWrapping) {
  auto ctx = make_context();
  parsers::where::constants::reset();
  auto list = factory::create_list();
  list->push_back(make_string("9223372036854775807"));
  list->push_back(make_string("s"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  EXPECT_THROW(fun->evaluate(type_date, ctx, list), std::out_of_range);
}

TEST(FunctionConvert, ConvertTimeUnitOverflowThrowsInsteadOfWrapping) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_string("9223372036854775807"));
  list->push_back(make_string("w"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  EXPECT_THROW(fun->evaluate(type_date, ctx, list), std::out_of_range);
}

TEST(FunctionConvert, ConvertFloatTimeOverflowThrowsInsteadOfWrapping) {
  // The float branch added llround(...) to now unchecked: 9.2233720368e18 s
  // is within ~55 million seconds of LLONG_MAX, so adding now overflows.
  auto ctx = make_context();
  parsers::where::constants::reset();
  auto list = factory::create_list();
  list->push_back(make_float(9.2233720368e18));
  list->push_back(make_string("s"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  EXPECT_THROW(fun->evaluate(type_date, ctx, list), std::out_of_range);
}

TEST(FunctionConvert, ConvertFloatTimeUnitOverflowThrowsInsteadOfRoundingToGarbage) {
  // 1.5e17 weeks is ~9.1e22 seconds: llround's result is unspecified there.
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_float(1.5e17));
  list->push_back(make_string("w"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  EXPECT_THROW(fun->evaluate(type_date, ctx, list), std::out_of_range);
}

TEST(FunctionConvert, ConvertFloatSizeOverflowThrowsInsteadOfRoundingToGarbage) {
  // 1e16 TiB is ~1.1e28 bytes: llround's result is unspecified out of range.
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_float(1e16));
  list->push_back(make_string("t"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  EXPECT_THROW(fun->evaluate(type_size, ctx, list), std::out_of_range);
}

TEST(FunctionConvert, ConvertIntAndFloatAgreeOnMultiCharacterUnits) {
  // The first character decides on both branches: 'min' is minutes and 'kb'
  // is KiB whether the count is written 2 or 2.5.
  auto ctx = make_context();
  parsers::where::constants::reset();
  const long long now = parsers::where::constants::get_now();
  auto int_list = factory::create_list();
  int_list->push_back(make_int(2));
  int_list->push_back(make_string("min"));
  auto float_list = factory::create_list();
  float_list->push_back(make_float(2.5));
  float_list->push_back(make_string("min"));
  EXPECT_EQ(op_factory::get_binary_function(ctx, "convert", int_list)->evaluate(type_date, ctx, int_list)->get_int_value(ctx), now + 120);
  EXPECT_EQ(op_factory::get_binary_function(ctx, "convert", float_list)->evaluate(type_date, ctx, float_list)->get_int_value(ctx), now + 150);

  auto kb_list = factory::create_list();
  kb_list->push_back(make_int(2));
  kb_list->push_back(make_string("kb"));
  EXPECT_EQ(op_factory::get_binary_function(ctx, "convert", kb_list)->evaluate(type_size, ctx, kb_list)->get_int_value(ctx), 2048);
}

TEST(FunctionConvert, ConvertTimeNegativeOffsetStillConverts) {
  auto ctx = make_context();
  auto list = factory::create_list();
  list->push_back(make_int(-2));
  list->push_back(make_string("d"));
  auto fun = op_factory::get_binary_function(ctx, "convert", list);
  const long long before = parsers::where::constants::get_now();
  auto result = fun->evaluate(type_date, ctx, list);
  const long long after = parsers::where::constants::get_now();
  EXPECT_GE(result->get_int_value(ctx), before - 2 * 24 * 60 * 60);
  EXPECT_LE(result->get_int_value(ctx), after - 2 * 24 * 60 * 60);
}

// ======================================================================
// neg function — via op_factory::get_binary_function
// ======================================================================

TEST(FunctionNeg, NegOnBoolTrueReturnsFalse) {
  auto ctx = make_context();
  auto subject = make_int(1);
  subject->set_type(type_bool);
  auto fun = op_factory::get_binary_function(ctx, "neg", subject);
  auto result = fun->evaluate(type_bool, ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), 0);
}

TEST(FunctionNeg, NegOnBoolFalseReturnsTrue) {
  auto ctx = make_context();
  auto subject = make_int(0);
  subject->set_type(type_bool);
  auto fun = op_factory::get_binary_function(ctx, "neg", subject);
  auto result = fun->evaluate(type_bool, ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), 1);
}

TEST(FunctionNeg, NegOnIntNegates) {
  auto ctx = make_context();
  auto subject = make_int(42);
  auto fun = op_factory::get_binary_function(ctx, "neg", subject);
  auto result = fun->evaluate(type_int, ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), -42);
}

TEST(FunctionNeg, NegOnIntMinThrowsInsteadOfOverflowing) {
  // -LLONG_MIN does not fit a long long (signed overflow).
  auto ctx = make_context();
  auto subject = make_int((std::numeric_limits<long long>::min)());
  auto fun = op_factory::get_binary_function(ctx, "neg", subject);
  EXPECT_THROW(fun->evaluate(type_int, ctx, subject), std::out_of_range);
}

TEST(FunctionNeg, NegOnDateMirrorsAroundNow) {
  auto ctx = make_context();
  parsers::where::constants::reset();
  const long long now = parsers::where::constants::get_now();
  auto subject = make_int(now + 3600);
  auto fun = op_factory::get_binary_function(ctx, "neg", subject);
  auto result = fun->evaluate(type_date, ctx, subject);
  EXPECT_EQ(result->get_int_value(ctx), now - 3600);
}

TEST(FunctionNeg, NegOnFarDateThrowsInsteadOfOverflowing) {
  auto ctx = make_context();
  parsers::where::constants::reset();
  auto subject = make_int((std::numeric_limits<long long>::min)() + 1);
  auto fun = op_factory::get_binary_function(ctx, "neg", subject);
  EXPECT_THROW(fun->evaluate(type_date, ctx, subject), std::out_of_range);
}

// ======================================================================
// operator_binand / operator_binor — these delegate to and/or
// ======================================================================

TEST(OperatorBinAnd, TrueTrueReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_binand, make_int(1), make_int(1), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorBinAnd, TrueFalseReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_binand, make_int(1), make_int(0), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorBinOr, FalseTrueReturnsTrue) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_binor, make_int(0), make_int(1), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorBinOr, FalseFalseReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_binor, make_int(0), make_int(0), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// operator_false — fallback for unknown operators
// ======================================================================

TEST(OperatorFalse, UnknownOperatorReturnsError) {
  auto ctx = make_context();
  // op_inv is not handled, so it falls through to operator_false
  auto bin_op = op_factory::get_binary_operator(op_inv, make_int(1), make_int(2));
  auto result = bin_op->evaluate(ctx, make_int(1), make_int(2));
  EXPECT_TRUE(ctx->has_error());
}

// ======================================================================
// Edge cases with negative and large numbers
// ======================================================================

TEST(OperatorEq, LargeNumbers) {
  auto ctx = make_context();
  long long large = 9999999999LL;
  auto result = eval_bin_op(op_eq, make_int(large), make_int(large), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGt, NegativeNumbers) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_int(-1), make_int(-5), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLt, NegativeNumbers) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_int(-10), make_int(-5), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorGe, BoundaryEqualValues) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_ge, make_int(0), make_int(0), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLe, BoundaryEqualValues) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_le, make_int(0), make_int(0), ctx);
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// String comparison edge cases
// ======================================================================

TEST(OperatorEq, StringCaseSensitive) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_eq, make_string("Hello"), make_string("hello"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorGt, StringLexicographic) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_gt, make_string("z"), make_string("a"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorLt, StringLexicographic) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_lt, make_string("a"), make_string("z"), ctx);
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// Regexp edge cases
// ======================================================================

TEST(OperatorRegexp, FullMatch) {
  auto ctx = make_context();
  // regex_match requires full match
  auto result = eval_bin_op(op_regexp, make_string("abc"), make_string("abc"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorRegexp, PartialDoesNotMatch) {
  auto ctx = make_context();
  // regex_match requires full match, so "bc" should not match "abc"
  auto result = eval_bin_op(op_regexp, make_string("abc"), make_string("bc"), ctx);
  EXPECT_FALSE(result.is_true());
}

TEST(OperatorRegexp, DotStarMatchesAnything) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_regexp, make_string("anything goes here"), make_string(".*"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNotRegexp, PartialDoesNotMatch) {
  auto ctx = make_context();
  // regex_match requires full match, "bc" does not match "abc", so not_regexp returns true
  auto result = eval_bin_op(op_not_regexp, make_string("abc"), make_string("bc"), ctx);
  EXPECT_TRUE(result.is_true());
}

TEST(OperatorNotRegexp, DotStarMatchesReturnsFalse) {
  auto ctx = make_context();
  auto result = eval_bin_op(op_not_regexp, make_string("anything"), make_string(".*"), ctx);
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// Operands an operator cannot use. An error alone is not enough: the result
// has to be unsure where the operand could not be read, since a sure false
// reads as "checked, and fine" (see even_simpler_bool_binary_operator_impl).
// ======================================================================

namespace {
// A node of a declared type whose value cannot be read as anything.
struct unreadable_node final : any_node {
  explicit unreadable_node(value_type type) : any_node(type) {}
  value_container get_value(evaluation_context, value_type) const override { return value_container::create_nil(); }
  std::list<node_type> get_list_value(evaluation_context) const override { return std::list<node_type>(); }
  bool can_evaluate() const override { return false; }
  node_type evaluate(evaluation_context) const override { return factory::create_false(); }
  bool bind(object_converter) override { return true; }
  value_type infer_type(object_converter) override { return get_type(); }
  value_type infer_type(object_converter, value_type) override { return get_type(); }
  bool find_performance_data(evaluation_context, performance_collector &) override { return false; }
  bool static_evaluate(evaluation_context) const override { return false; }
  bool require_object(evaluation_context) const override { return false; }
  std::string to_string() const override { return "unreadable"; }
  std::string to_string(evaluation_context) const override { return "unreadable"; }
};

node_type make_unreadable(value_type type) { return std::make_shared<unreadable_node>(type); }

node_type make_literal(value_type type) {
  if (type == type_int) return make_int(1);
  if (type == type_float) return make_float(1.0);
  return make_string("1");
}

const std::initializer_list<operators> comparison_operators = {op_eq, op_ne, op_gt, op_lt, op_ge, op_le};
}  // namespace

TEST(UnusableOperand, AComparisonIsUnsureNotFalse) {
  for (const operators op : comparison_operators) {
    for (const value_type t : {type_int, type_float, type_string}) {
      for (const bool on_the_left : {true, false}) {
        auto ctx = make_context();
        const node_type bad = make_unreadable(t);
        const node_type good = make_literal(t);
        const value_container v = on_the_left ? eval_bin_op(op, bad, good, ctx) : eval_bin_op(op, good, bad, ctx);
        EXPECT_EQ(v.get_int(), 0) << "operator " << op << " type " << t;
        EXPECT_TRUE(v.is_unsure) << "operator " << op << " type " << t;
        EXPECT_EQ(ctx->get_error(), "invalid type") << "operator " << op << " type " << t;
      }
    }
  }
}

TEST(UnusableOperand, APatternMatchIsUnsureNotFalse) {
  for (const operators op : {op_like, op_not_like, op_regexp, op_not_regexp}) {
    auto ctx = make_context();
    const value_container v = eval_bin_op(op, make_unreadable(type_string), make_string("a.*"), ctx);
    EXPECT_EQ(v.get_int(), 0) << "operator " << op;
    EXPECT_TRUE(v.is_unsure) << "operator " << op;
    EXPECT_EQ(ctx->get_error(), "invalid type") << "operator " << op;
    // A number is matched on its text, and one that cannot be read throws:
    // parser::evaluate() turns that into the same unsure false.
    for (const value_type t : {type_int, type_float}) {
      EXPECT_THROW(eval_bin_op(op, make_unreadable(t), make_string("a.*"), ctx), filter_exception) << "operator " << op << " type " << t;
    }
  }
}

TEST(UnusableOperand, ComparingDifferentTypesIsAnError) {
  for (const operators op : comparison_operators) {
    auto ctx = make_context();
    EXPECT_EQ(eval_bin_op(op, make_string("1"), make_int(1), ctx).get_int(), 0);
    EXPECT_EQ(ctx->get_error(), "Invalid types (not same) for binary operator") << "operator " << op;
  }
}

TEST(UnusableOperand, LogicNeedsNumbersOnBothSides) {
  for (const operators op : {op_and, op_or}) {
    auto mixed = make_context();
    EXPECT_EQ(eval_bin_op(op, make_int(1), make_string("x"), mixed).get_int(), 0);
    EXPECT_NE(mixed->get_error().find("Incompatible types in binary operator"), std::string::npos) << mixed->get_error();
    auto strings = make_context();
    EXPECT_EQ(eval_bin_op(op, make_string("x"), make_string("x"), strings).get_int(), 0);
    EXPECT_NE(strings->get_error().find("Invalid types in binary operator"), std::string::npos) << strings->get_error();
  }
}

TEST(UnusableOperand, ATypeWithNoComparisonIsAnError) {
  auto ctx = make_context();
  EXPECT_EQ(eval_bin_op(op_eq, make_unreadable(type_tbd), make_unreadable(type_tbd), ctx).get_int(), 0);
  EXPECT_EQ(ctx->get_error(), "missing impl for simple bool binary operator");
  ctx->clear();
  EXPECT_EQ(eval_bin_op(op_like, make_unreadable(type_tbd), make_string("x"), ctx).get_int(), 0);
  EXPECT_NE(ctx->get_error().find("missing impl for pattern binary operator"), std::string::npos) << ctx->get_error();
}
