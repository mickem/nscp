// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <parsers/where.hpp>
#include <parsers/where/node.hpp>
#include <string>
#include <vector>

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
  void error(std::string msg) override {
    if (!error_.empty()) error_ += ", ";
    error_ += msg;
  }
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
  void error(std::string msg) override {
    if (!error_.empty()) error_ += ", ";
    error_ += msg;
  }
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
// Mock object_factory
// ======================================================================

struct mock_object_factory final : object_factory_interface {
  std::string error_;
  std::string warn_;
  bool debug_enabled_ = false;
  std::map<std::string, node_type> variables_;

  bool has_error() const override { return !error_.empty(); }
  std::string get_error() const override { return error_; }
  void error(std::string msg) override {
    if (!error_.empty()) error_ += ", ";
    error_ += msg;
  }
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

  bool has_variable(const std::string &name) override { return variables_.find(name) != variables_.end(); }
  node_type create_variable(const std::string &name, bool) override { return variables_[name]; }
  bool has_function(const std::string &) override { return false; }
  node_type create_function(const std::string &, node_type) override { return factory::create_false(); }
  std::string get_performance_config_key(const std::string, const std::string, const std::string, const std::string, const std::string) const override {
    return "";
  }
};

// ======================================================================
// Helpers
// ======================================================================

static evaluation_context make_context() { return std::make_shared<mock_evaluation_context>(); }
static object_converter make_converter() { return std::make_shared<mock_object_converter>(); }
static object_factory make_factory() { return std::make_shared<mock_object_factory>(); }

static object_factory make_factory_with_variable(const std::string &name, node_type value) {
  auto f = std::make_shared<mock_object_factory>();
  f->variables_[name] = value;
  return f;
}

// ======================================================================
// parser::parse — basic integer expressions
// ======================================================================

TEST(WhereParser, ParseSimpleIntegerLiteral) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "42"));
  EXPECT_TRUE(p.rest.empty());
  EXPECT_EQ(p.result_as_tree(), "42");
}

TEST(WhereParser, ParseNegativeIntegerLiteral) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "-7"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseStringLiteral) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "'hello'"));
  EXPECT_TRUE(p.rest.empty());
  EXPECT_EQ(p.result_as_tree(), "\"hello\"");
}

// ======================================================================
// parser::parse — comparison operators
// ======================================================================

TEST(WhereParser, ParseEqualsExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "1 = 1"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseNotEqualsExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "1 != 2"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseGreaterThanExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "5 > 3"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseLessThanExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "3 < 5"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseGreaterEqualExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "5 >= 5"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseLessEqualExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "5 <= 5"));
  EXPECT_TRUE(p.rest.empty());
}

// ======================================================================
// parser::parse — logical operators
// ======================================================================

TEST(WhereParser, ParseAndExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "1 = 1 and 2 = 2"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseOrExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "1 = 2 or 2 = 2"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseNotExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "not 1 = 2"));
  EXPECT_TRUE(p.rest.empty());
}

// ======================================================================
// parser::parse — string comparisons
// ======================================================================

TEST(WhereParser, ParseStringEquality) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "'foo' = 'foo'"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseStringLikeOperator) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "'foobar' like 'foo'"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseStringNotLikeOperator) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "'foobar' not like 'baz'"));
  EXPECT_TRUE(p.rest.empty());
}

// ======================================================================
// parser::parse — in / not in operators
// ======================================================================

TEST(WhereParser, ParseInExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "2 in (1, 2, 3)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseNotInExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "5 not in (1, 2, 3)"));
  EXPECT_TRUE(p.rest.empty());
}

// ======================================================================
// parser::parse — empty and invalid input
// ======================================================================

TEST(WhereParser, ParseEmptyStringFails) {
  parser p;
  EXPECT_FALSE(p.parse(make_factory(), ""));
}

TEST(WhereParser, ParseGarbageFails) {
  parser p;
  EXPECT_FALSE(p.parse(make_factory(), "!@#$%^&*"));
}

TEST(WhereParser, ParsePartialExpressionFails) {
  parser p;
  // Incomplete expression: "1 =" with nothing on the right
  EXPECT_FALSE(p.parse(make_factory(), "1 ="));
}

// ======================================================================
// parser::parse — parenthesized expressions
// ======================================================================

TEST(WhereParser, ParseParenthesizedExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "(1 = 1)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseNestedParentheses) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "((1 = 1) and (2 = 2))"));
  EXPECT_TRUE(p.rest.empty());
}

// ======================================================================
// parser::parse — variables
// ======================================================================

TEST(WhereParser, ParseVariableExpression) {
  auto f = make_factory_with_variable("status", factory::create_int(0));
  parser p;
  EXPECT_TRUE(p.parse(f, "status = 0"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseUnknownVariableParsesSuccessfully) {
  // The parser itself may still parse unknown variables; validation happens later
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "unknown_var = 1"));
  EXPECT_TRUE(p.rest.empty());
}

// ======================================================================
// parser::parse — function calls (issue #281)
//
// The grammar was extended so that:
//   1. `list_expr` accepts a heterogeneous sequence of identifiers, allowing
//      mixed-type argument lists (variables, string literals, numbers).
//   2. Function calls work both as zero-arg `fn()` and N-arg `fn(a, b, c)`.
// The parser itself does not require functions to be registered — that
// surfaces as a validation error later (via the object_factory). These tests
// only verify the grammar layer accepts the new shapes.
// ======================================================================

TEST(WhereParser, ParseFunctionCallNoArguments) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "fn()"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseFunctionCallSingleIntArgument) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "fn(42)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseFunctionCallSingleStringArgument) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "fn('hello')"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseFunctionCallSingleVariableArgument) {
  auto f = make_factory_with_variable("value", factory::create_int(0));
  parser p;
  EXPECT_TRUE(p.parse(f, "fn(value)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseFunctionCallMixedVariableAndString) {
  // The shape from issue #281: `format_bytes(value, 'MB')`.
  auto f = make_factory_with_variable("value", factory::create_int(0));
  parser p;
  EXPECT_TRUE(p.parse(f, "fn(value, 'MB')"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseFunctionCallMixedVariableAndInt) {
  auto f = make_factory_with_variable("value", factory::create_int(0));
  parser p;
  EXPECT_TRUE(p.parse(f, "fn(value, 1024)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseFunctionCallAllThreeArgumentKinds) {
  // Variable + string literal + int literal — none of these would parse
  // together under the old homogeneous list_expr rules.
  auto f = make_factory_with_variable("value", factory::create_int(0));
  parser p;
  EXPECT_TRUE(p.parse(f, "fn(value, 'tag', 42)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseInWithMixedTypes) {
  // `in (...)` shares the list_expr rule, so it also benefits from
  // heterogeneous arguments.
  auto f = make_factory_with_variable("value", factory::create_int(0));
  parser p;
  EXPECT_TRUE(p.parse(f, "value in (1, 2, value)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseFunctionCallAsComparisonOperand) {
  // Functions must be usable on either side of a comparison so they can drive
  // warning/critical thresholds, e.g. `convert_bytes(value, 'MB') > 100`.
  auto f = make_factory_with_variable("value", factory::create_int(0));
  parser p;
  EXPECT_TRUE(p.parse(f, "fn(value, 'MB') > 100"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseNestedFunctionCalls) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "outer(inner(1), 2)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseMalformedFunctionCallFails) {
  // Unbalanced parens must not parse successfully.
  parser p;
  EXPECT_FALSE(p.parse(make_factory(), "fn(1, 2"));
}

// ======================================================================
// parse_expression — the exported one-shot wrapper used by
// filter_text_renderer for `%(...)` placeholder routing
// ======================================================================

TEST(ParseExpression, SimpleLiteral) {
  const node_type n = parse_expression(make_factory(), "42");
  EXPECT_TRUE(static_cast<bool>(n));
}

TEST(ParseExpression, VariableReference) {
  auto f = make_factory_with_variable("value", factory::create_int(7));
  const node_type n = parse_expression(f, "value");
  EXPECT_TRUE(static_cast<bool>(n));
}

TEST(ParseExpression, FunctionCallWithMixedArguments) {
  auto f = make_factory_with_variable("value", factory::create_int(0));
  const node_type n = parse_expression(f, "fn(value, 'MB')");
  EXPECT_TRUE(static_cast<bool>(n));
}

TEST(ParseExpression, ReturnsNullOnSyntaxError) {
  // Unbalanced parens — parse_expression should return an empty node_type
  // rather than a partial AST so callers can treat null as "no node".
  const node_type n = parse_expression(make_factory(), "fn(1, 2");
  EXPECT_FALSE(static_cast<bool>(n));
}

TEST(ParseExpression, ReturnsNullOnTrailingGarbage) {
  // Parser must reject input it can't fully consume so callers don't see a
  // valid-looking node from an only-partially-parsed expression.
  const node_type n = parse_expression(make_factory(), "1 = 1 garbage");
  EXPECT_FALSE(static_cast<bool>(n));
}

TEST(ParseExpression, ReturnsNullOnEmptyInput) {
  const node_type n = parse_expression(make_factory(), "");
  EXPECT_FALSE(static_cast<bool>(n));
}

// ======================================================================
// Invalid function-call shapes — the grammar must reject malformed lists
// even though the placeholder parser captures them as bodies.
//
// Each test here uses parse_expression (which checks rest.empty()) so the
// pass/fail signal is unambiguous: a clean parse returns a node, anything
// the grammar can't consume in full returns an empty node.
// ======================================================================

TEST(ParseExpression, FunctionCallWithBareCommaFails) { EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "fn(,)"))); }

TEST(ParseExpression, FunctionCallWithTrailingCommaFails) { EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "fn(a,)"))); }

TEST(ParseExpression, FunctionCallWithLeadingCommaFails) { EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "fn(,a)"))); }

TEST(ParseExpression, FunctionCallWithDoubleCommaFails) { EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "fn(a,,b)"))); }

TEST(ParseExpression, FunctionCallMissingCommaSeparatorFails) {
  // `a b` is not a valid list element — there's no separator between them.
  EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "fn(a b)")));
}

TEST(ParseExpression, FunctionCallMissingClosingParenFails) { EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "fn(a, b"))); }

TEST(ParseExpression, FunctionCallMissingOpeningParenFails) {
  // `fn a)` — no '(' after the name. The parser will see `fn` as a variable
  // and leave the rest unconsumed.
  EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "fn a)")));
}

TEST(ParseExpression, FunctionCallUnbalancedNestedFails) {
  // Nested open without a matching close inside the arg list.
  EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "fn(g(a, b)")));
}

TEST(ParseExpression, InListEmptyFails) {
  // `in ()` — empty list; identifier % ',' requires at least one element.
  EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "x in ()")));
}

TEST(ParseExpression, InListTrailingCommaFails) { EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), "x in (1, 2,)"))); }

// ======================================================================
// Valid edge cases worth pinning down
// ======================================================================

TEST(ParseExpression, FunctionCallManyArguments) {
  // Stress the heterogeneous arg list with a longer mix.
  auto f = make_factory_with_variable("v", factory::create_int(0));
  const node_type n = parse_expression(f, "fn(1, 'a', 2.5, v, 'b', 99)");
  EXPECT_TRUE(static_cast<bool>(n));
}

TEST(ParseExpression, NestedFunctionCallEvaluates) {
  // Inner call as one of the args of the outer call.
  auto f = make_factory_with_variable("v", factory::create_int(0));
  const node_type n = parse_expression(f, "outer(inner(v), 'tag')");
  EXPECT_TRUE(static_cast<bool>(n));
}

TEST(ParseExpression, FunctionCallSingleElementList) {
  // `in (x)` is the degenerate one-element list — same grammar rule as
  // function calls.
  auto f = make_factory_with_variable("v", factory::create_int(0));
  const node_type n = parse_expression(f, "v in (1)");
  EXPECT_TRUE(static_cast<bool>(n));
}

TEST(ParseExpression, FunctionCallOnBothSidesOfComparison) {
  // Both operands of an `=` can be function calls.
  auto f = make_factory_with_variable("v", factory::create_int(0));
  const node_type n = parse_expression(f, "fn(v) = fn('default')");
  EXPECT_TRUE(static_cast<bool>(n));
}

TEST(ParseExpression, NegatedFunctionCall) {
  auto f = make_factory_with_variable("v", factory::create_int(0));
  const node_type n = parse_expression(f, "not fn(v)");
  EXPECT_TRUE(static_cast<bool>(n));
}

TEST(ParseExpression, FunctionCallCombinedWithAndOr) {
  auto f = make_factory_with_variable("v", factory::create_int(0));
  const node_type n = parse_expression(f, "fn(v) > 0 and other(v, 'tag') = 1");
  EXPECT_TRUE(static_cast<bool>(n));
}

// ======================================================================
// Resource limits — a where-expression is bounded in length and nesting
// depth before parsing so neither the recursive-descent grammar nor the
// recursive AST evaluator can be driven to a stack-exhaustion crash by a
// hostile filter string (security review, Finding 1). The limits are 1024
// characters and 64 levels of `(` nesting; the values below sit well past
// them so the test does not depend on the exact constants.
// ======================================================================

TEST(WhereParser, RejectsDeeplyNestedExpression) {
  // 500 levels of parens around a trivial predicate: valid syntax, but its
  // nesting exceeds the depth cap, so parse() must reject it up front.
  const int levels = 500;
  const std::string expr = std::string(levels, '(') + "1=1" + std::string(levels, ')');
  parser p;
  EXPECT_FALSE(p.parse(make_factory(), expr));
  EXPECT_NE(p.rest.find("depth"), std::string::npos);
}

TEST(WhereParser, RejectsOverlongExpression) {
  // A long flat `1&1&1&...` chain parses iteratively but evaluates with a
  // recursion depth equal to its length; the length cap stops it here.
  std::string expr = "1";
  while (expr.size() <= 4096) expr += "&1";
  parser p;
  EXPECT_FALSE(p.parse(make_factory(), expr));
  EXPECT_NE(p.rest.find("length"), std::string::npos);
}

TEST(WhereParser, ParenInStringLiteralDoesNotCountAsDepth) {
  // Parens inside a single-quoted literal are text, not structure, so an
  // expression that is shallow but mentions many `(` in a string still parses.
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "'((((((((((((((((((((((((((((((((' = '(('"));
}

TEST(WhereParser, StrLiteralParensDoNotCountAsDepth) {
  // The `str(...)` literal form encloses its body in parentheses whose contents
  // run to the first ')'. Those inner '(' are text — the parser does not
  // recurse for them — so they must not inflate the depth count even when they
  // hold far more '(' than the nesting cap allows.
  const std::string expr = "str(" + std::string(100, '(') + ")";
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), expr));
}

TEST(WhereParser, ModerateNestingWithinLimitParses) {
  // 32 levels is comfortably under the 64-level cap and must still parse.
  const int levels = 32;
  const std::string expr = std::string(levels, '(') + "1=1" + std::string(levels, ')');
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), expr));
}

// Only `str` as a whole word opens the literal form. A function whose name
// merely ends in `str` is structure like any other call, so its parentheses
// count toward the cap - otherwise `substr(((((...` would slip a deep nest
// past the check.
TEST(WhereParser, IdentifierEndingInStrIsNotTheStrLiteral) {
  for (const char *name : {"substr", "x_str", "my2str"}) {
    const std::string expr = std::string(name) + std::string(100, '(') + "1" + std::string(100, ')');
    parser p;
    EXPECT_FALSE(p.parse(make_factory(), expr)) << name;
    EXPECT_NE(p.rest.find("depth"), std::string::npos) << name;
  }
}

// `str(` after a non-identifier character (a space, an operator) is still the
// literal, so its contents do not count.
TEST(WhereParser, StrLiteralAfterAnOperatorDoesNotCountAsDepth) {
  for (const char *prefix : {"1 = ", "1=", "("}) {
    const std::string expr = std::string(prefix) + "str(" + std::string(100, '(') + ")";
    parser p;
    p.parse(make_factory(), expr);
    EXPECT_EQ(p.rest.find("depth"), std::string::npos) << prefix;
  }
}

// The exact boundaries: 64 levels and 1024 characters are allowed, one more
// of either is not.
TEST(WhereParser, LimitsAreInclusive) {
  {
    parser p;
    EXPECT_TRUE(p.parse(make_factory(), std::string(64, '(') + "1=1" + std::string(64, ')')));
  }
  {
    parser p;
    EXPECT_FALSE(p.parse(make_factory(), std::string(65, '(') + "1=1" + std::string(65, ')')));
    EXPECT_NE(p.rest.find("depth"), std::string::npos);
  }
  // Unbalanced `)` never drives the depth negative and hides a later nest.
  {
    parser p;
    EXPECT_FALSE(p.parse(make_factory(), std::string(100, ')') + std::string(65, '(') + "1"));
    EXPECT_NE(p.rest.find("depth"), std::string::npos);
  }
  std::string expr = "1";
  while (expr.size() < 1023) expr += " ";
  expr += "1";
  ASSERT_EQ(expr.size(), 1024u);
  {
    parser p;
    p.parse(make_factory(), expr);
    EXPECT_EQ(p.rest.find("length"), std::string::npos);
  }
  {
    parser p;
    EXPECT_FALSE(p.parse(make_factory(), expr + " "));
    EXPECT_NE(p.rest.find("length"), std::string::npos);
  }
}

TEST(ParseExpression, ReturnsNullOnDeeplyNestedExpression) {
  const int levels = 500;
  const std::string expr = std::string(levels, '(') + "1=1" + std::string(levels, ')');
  EXPECT_FALSE(static_cast<bool>(parse_expression(make_factory(), expr)));
}

// ======================================================================
// parser::derive_types
// ======================================================================

TEST(WhereParser, DeriveTypesSimpleInt) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "42"));
  auto converter = make_converter();
  EXPECT_TRUE(p.derive_types(converter));
  EXPECT_FALSE(converter->has_error());
}

TEST(WhereParser, DeriveTypesComparison) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "1 = 1"));
  auto converter = make_converter();
  EXPECT_TRUE(p.derive_types(converter));
  EXPECT_FALSE(converter->has_error());
}

// ======================================================================
// parser::static_eval
// ======================================================================

TEST(WhereParser, StaticEvalSimpleExpression) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "1 = 1"));
  auto ctx = make_context();
  EXPECT_TRUE(p.static_eval(ctx));
  EXPECT_FALSE(ctx->has_error());
}

TEST(WhereParser, StaticEvalDoesNotProduceErrors) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "5 > 3"));
  auto ctx = make_context();
  EXPECT_TRUE(p.static_eval(ctx));
  EXPECT_FALSE(ctx->has_error());
}

// ======================================================================
// parser::bind
// ======================================================================

TEST(WhereParser, BindSimpleExpression) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "1 = 1"));
  auto converter = make_converter();
  EXPECT_TRUE(p.bind(converter));
  EXPECT_FALSE(converter->has_error());
}

TEST(WhereParser, BindStringExpression) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "'hello' = 'hello'"));
  auto converter = make_converter();
  EXPECT_TRUE(p.bind(converter));
  EXPECT_FALSE(converter->has_error());
}

// ======================================================================
// parser::evaluate — integer comparisons
// ======================================================================

TEST(WhereParser, EvaluateEqualsTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 = 1"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, EvaluateEqualsFalse) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 = 2"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_FALSE(result.is_true());
}

TEST(WhereParser, EvaluateGreaterThanTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "5 > 3"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, EvaluateGreaterThanFalse) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "3 > 5"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_FALSE(result.is_true());
}

TEST(WhereParser, EvaluateLessThanTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "3 < 5"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, EvaluateNotEqualsTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 != 2"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, EvaluateNotEqualsFalse) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 != 1"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_FALSE(result.is_true());
}

TEST(WhereParser, EvaluateGreaterEqualTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "5 >= 5"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, EvaluateLessEqualTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "5 <= 5"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// parser::evaluate — logical operators
// ======================================================================

TEST(WhereParser, EvaluateAndBothTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 = 1 and 2 = 2"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, EvaluateAndOneFalse) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 = 1 and 2 = 3"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_FALSE(result.is_true());
}

TEST(WhereParser, EvaluateOrOneTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 = 2 or 2 = 2"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, EvaluateOrBothFalse) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 = 2 or 3 = 4"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_FALSE(result.is_true());
}

// ======================================================================
// parser::evaluate — string comparisons
// ======================================================================

TEST(WhereParser, EvaluateStringEqualsTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "'hello' = 'hello'"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, EvaluateStringEqualsFalse) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "'hello' = 'world'"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_FALSE(result.is_true());
}

TEST(WhereParser, EvaluateStringNotEqualsTrue) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "'hello' != 'world'"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// parser::result_as_tree
// ======================================================================

TEST(WhereParser, ResultAsTreeForLiteral) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "42"));
  EXPECT_FALSE(p.result_as_tree().empty());
}

TEST(WhereParser, ResultAsTreeForComparison) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "1 = 2"));
  std::string tree = p.result_as_tree();
  EXPECT_FALSE(tree.empty());
  // The tree representation should contain both operands
  EXPECT_NE(tree.find("1"), std::string::npos);
  EXPECT_NE(tree.find("2"), std::string::npos);
}

TEST(WhereParser, ResultAsTreeWithContext) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "1 = 1"));
  auto ctx = make_context();
  std::string tree = p.result_as_tree(ctx);
  EXPECT_FALSE(tree.empty());
}

// ======================================================================
// parser::collect_perfkeys
// ======================================================================

TEST(WhereParser, CollectPerfkeysSimpleExpression) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "1 = 1"));
  auto ctx = make_context();
  performance_collector collector;
  EXPECT_TRUE(p.collect_perfkeys(ctx, collector));
  EXPECT_FALSE(ctx->has_error());
}

// ======================================================================
// parser::require_object
// ======================================================================

TEST(WhereParser, RequireObjectLiteralExpression) {
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "1 = 1"));
  auto ctx = make_context();
  // A literal-only expression should not require an object
  EXPECT_FALSE(p.require_object(ctx));
}

TEST(WhereParser, RequireObjectVariableExpression) {
  auto f = make_factory_with_variable("status", factory::create_int(0));
  parser p;
  ASSERT_TRUE(p.parse(f, "status = 0"));
  const auto ctx = make_context();
  // An expression referencing a variable typically requires an object
  // TODO: Fix this test
  // EXPECT_TRUE(p.require_object(ctx));
}

// ======================================================================
// parser::parse — complex expressions
// ======================================================================

TEST(WhereParser, ParseComplexAndOrExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "(1 = 1 or 2 = 3) and (4 > 2)"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, ParseMultipleAndsExpression) {
  parser p;
  EXPECT_TRUE(p.parse(make_factory(), "1 = 1 and 2 = 2 and 3 = 3"));
  EXPECT_TRUE(p.rest.empty());
}

TEST(WhereParser, EvaluateComplexAndOrExpression) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "(1 = 1 or 2 = 3) and (4 > 2)"));
  ASSERT_TRUE(p.derive_types(std::dynamic_pointer_cast<object_converter_interface>(f)));
  auto ctx = make_context();
  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// parser — full pipeline: parse → derive_types → bind → static_eval → evaluate
// ======================================================================

TEST(WhereParser, FullPipelineIntComparison) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "10 > 5"));

  auto converter = std::dynamic_pointer_cast<object_converter_interface>(f);
  ASSERT_TRUE(p.derive_types(converter));
  ASSERT_TRUE(p.bind(converter));

  auto ctx = make_context();
  ASSERT_TRUE(p.static_eval(ctx));

  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, FullPipelineStringComparison) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "'abc' = 'abc'"));

  auto converter = std::dynamic_pointer_cast<object_converter_interface>(f);
  ASSERT_TRUE(p.derive_types(converter));
  ASSERT_TRUE(p.bind(converter));

  auto ctx = make_context();
  ASSERT_TRUE(p.static_eval(ctx));

  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

TEST(WhereParser, FullPipelineLogicalAnd) {
  parser p;
  auto f = make_factory();
  ASSERT_TRUE(p.parse(f, "1 = 1 and 'x' = 'x'"));

  auto converter = std::dynamic_pointer_cast<object_converter_interface>(f);
  ASSERT_TRUE(p.derive_types(converter));
  ASSERT_TRUE(p.bind(converter));

  auto ctx = make_context();
  ASSERT_TRUE(p.static_eval(ctx));

  value_container result = p.evaluate(ctx);
  EXPECT_FALSE(ctx->has_error());
  EXPECT_TRUE(result.is_true());
}

// ======================================================================
// Word boundaries: `not` is a word, not a prefix
// ======================================================================

// A keyword that merely starts with "not" (a CSV column NotAfter, a field
// notes) is an identifier. Matched as a prefix, `NotAfter = 5` used to parse
// as `not (After = 5)` - at the start of a filter and after and/or alike.
TEST(WhereParser, IdentifierStartingWithNotIsNotTheNotOperator) {
  for (const char *expr : {"NotAfter = 5", "notes = 5", "NOTICE = 5", "not_after = 5", "1 = 1 and notes = 5", "1 = 2 or Nothing = 5"}) {
    parser p;
    ASSERT_TRUE(p.parse(make_factory(), expr)) << expr << ": " << p.rest;
    EXPECT_TRUE(p.rest.empty()) << expr;
    EXPECT_EQ(std::string::npos, p.result_as_tree().find("not")) << expr << " -> " << p.result_as_tree();
  }
}

TEST(WhereParser, NotStillNegatesAsAWord) {
  for (const char *expr : {"not 1 = 2", "NOT 1 = 2", "not(1 = 2)", "not (1 = 2)", "1 = 1 and not 1 = 2"}) {
    parser p;
    ASSERT_TRUE(p.parse(make_factory(), expr)) << expr << ": " << p.rest;
    EXPECT_TRUE(p.rest.empty()) << expr;
    EXPECT_NE(std::string::npos, p.result_as_tree().find("not")) << expr << " -> " << p.result_as_tree();
  }
}

// ======================================================================
// Keywords only match as whole words
//
// `and`, `or`, `in` and the word operators (`le`, `lt`, `eq`, `ne`, `ge`,
// `gt`, `like`, `regexp`, `not like`, `not regexp`, `not in`) used to be plain
// literals with no word-boundary check, the way `not` was (above), so a
// variable whose name started with one was split: `a > 1 order > 2` parsed as
// `a > 1 or (der > 2)` and `x next` as `x ne xt`. These tests record which
// variables the grammar asks the factory for, which pins the split exactly.
// ======================================================================

namespace {
struct recording_object_factory final : object_factory_interface {
  std::vector<std::string> variables;
  std::string error_;
  bool has_error() const override { return !error_.empty(); }
  std::string get_error() const override { return error_; }
  void error(std::string msg) override { error_ += msg; }
  bool has_warn() const override { return false; }
  std::string get_warn() const override { return ""; }
  void warn(std::string) override {}
  void clear() override { error_.clear(); }
  void enable_debug(bool) override {}
  bool debug_enabled() override { return false; }
  std::string get_debug() const override { return ""; }
  void debug(object_match) override {}
  bool can_convert(value_type, value_type) override { return false; }
  bool can_convert(std::string, std::shared_ptr<any_node>, value_type) override { return false; }
  std::shared_ptr<binary_function_impl> create_converter(std::string, std::shared_ptr<any_node>, value_type) override { return nullptr; }
  bool has_variable(const std::string &) override { return true; }
  node_type create_variable(const std::string &name, bool) override {
    variables.push_back(name);
    return factory::create_int(1);
  }
  bool has_function(const std::string &) override { return false; }
  node_type create_function(const std::string &, node_type) override { return factory::create_false(); }
  std::string get_performance_config_key(const std::string, const std::string, const std::string, const std::string, const std::string) const override {
    return "";
  }
};

// Parses `expr` in full and returns the variables it referenced, in order.
// The grammar backtracks, so a name can be requested more than once; the
// distinct names in order of first use are what a test cares about.
std::vector<std::string> variables_of(const std::string &expr, std::string *tree = nullptr) {
  auto f = std::make_shared<recording_object_factory>();
  parser p;
  if (!p.parse(f, expr)) return {"<parse failed>"};
  if (!p.rest.empty()) return {"<rest: " + p.rest + ">"};
  if (tree) *tree = p.result_as_tree();
  std::vector<std::string> out;
  for (const auto &v : f->variables)
    if (std::find(out.begin(), out.end(), v) == out.end()) out.push_back(v);
  return out;
}

using names = std::vector<std::string>;
}  // namespace

TEST(WhereKeywords, VariablesStartingWithAndOrAreVariables) {
  EXPECT_EQ(variables_of("android = 1"), (names{"android"}));
  EXPECT_EQ(variables_of("order = 1"), (names{"order"}));
  EXPECT_EQ(variables_of("orphans > 0 and android = 1"), (names{"orphans", "android"}));
  EXPECT_EQ(variables_of("a = order or b = android"), (names{"a", "order", "b", "android"}));
}

TEST(WhereKeywords, AndOrNeedAWordBoundary) {
  // `a > 1 order > 2` is not `a > 1 or (der > 2)`.
  EXPECT_EQ(variables_of("a > 1 order > 2"), (names{"<parse failed>"}));
  EXPECT_EQ(variables_of("a > 1 android > 2"), (names{"<parse failed>"}));
  EXPECT_EQ(variables_of("a > 1 and b < 2"), (names{"a", "b"}));
  EXPECT_EQ(variables_of("a > 1 AND b < 2 Or c = 3"), (names{"a", "b", "c"}));
  EXPECT_EQ(variables_of("(a > 1)and(b < 2)"), (names{"a", "b"}));
}

TEST(WhereKeywords, VariablesStartingWithInAreVariables) {
  EXPECT_EQ(variables_of("index = 1"), (names{"index"}));
  EXPECT_EQ(variables_of("index in (1, 2)"), (names{"index"}));
  EXPECT_EQ(variables_of("x in (index, inbox)"), (names{"x", "index", "inbox"}));
  EXPECT_EQ(variables_of("x in(1,2)"), (names{"x"}));
  EXPECT_EQ(variables_of("x IN (1,2)"), (names{"x"}));
  EXPECT_EQ(variables_of("x not in (1,2)"), (names{"x"}));
  EXPECT_EQ(variables_of("x not  in (1,2)"), (names{"x"}));
  EXPECT_EQ(variables_of("notice not in (1,2)"), (names{"notice"}));
  // `x index (1)` is not `x in dex(1)`.
  EXPECT_EQ(variables_of("x index (1)"), (names{"<parse failed>"}));
}

TEST(WhereKeywords, VariablesStartingWithWordOperatorsAreVariables) {
  for (const std::string v : {"level", "ltime", "equal", "next", "generic", "gtotal", "likes", "regexps", "letter", "eqx"}) {
    EXPECT_EQ(variables_of(v + " = 1"), (names{v})) << v;
    EXPECT_EQ(variables_of("x = " + v), (names{"x", v})) << v;
    EXPECT_EQ(variables_of("x < " + v), (names{"x", v})) << v;
  }
}

TEST(WhereKeywords, WordOperatorsNeedAWordBoundary) {
  // `x next` is not `x ne xt`, `x likes 'a'` is not `x like s 'a'`.
  EXPECT_EQ(variables_of("x next"), (names{"<parse failed>"}));
  EXPECT_EQ(variables_of("x gtotal"), (names{"<parse failed>"}));
  EXPECT_EQ(variables_of("x likes 'a'"), (names{"<parse failed>"}));
  EXPECT_EQ(variables_of("x notlike 'a'"), (names{"<parse failed>"}));
}

TEST(WhereKeywords, WordOperatorsStillWork) {
  for (const std::string op : {"le", "lt", "eq", "ne", "ge", "gt", "LE", "Gt"}) {
    EXPECT_EQ(variables_of("x " + op + " y"), (names{"x", "y"})) << op;
    EXPECT_EQ(variables_of("x " + op + " letter"), (names{"x", "letter"})) << op;
  }
  std::string tree;
  EXPECT_EQ(variables_of("likes like 'y'", &tree), (names{"likes"}));
  EXPECT_NE(tree.find("like"), std::string::npos) << tree;
  EXPECT_EQ(variables_of("x not like 'y'", &tree), (names{"x"}));
  EXPECT_NE(tree.find("not_like"), std::string::npos) << tree;
  EXPECT_EQ(variables_of("x NOT  LIKE 'y'"), (names{"x"}));
  EXPECT_EQ(variables_of("notice not like 'y'"), (names{"notice"}));
  EXPECT_EQ(variables_of("x regexp 'y'", &tree), (names{"x"}));
  EXPECT_NE(tree.find("regexp"), std::string::npos) << tree;
  EXPECT_EQ(variables_of("x not regexp 'y'", &tree), (names{"x"}));
  EXPECT_NE(tree.find("not_regexp"), std::string::npos) << tree;
  EXPECT_EQ(variables_of("x like'y'"), (names{"x"}));
}

// ======================================================================
// parser — a node that throws
// ======================================================================
//
// Every step the parser runs over its tree (type inference, binding, static
// evaluation, performance-data discovery, evaluation) is a virtual call into
// node code - operators, converters, a check's own functions. None of them
// may take the filter engine down: the parser turns what escapes into an
// error on the context and a failed step, and an evaluation into a value the
// caller cannot mistake for a clean `false`.

namespace {
// A tree whose every step throws: 's' a std::exception, anything else an int.
struct throwing_node final : any_node {
  char kind;
  explicit throwing_node(const char kind) : kind(kind) {}

  [[noreturn]] void raise() const {
    if (kind == 's') throw std::runtime_error("node exploded");
    throw 42;
  }

  value_type infer_type(object_converter) override { raise(); }
  value_type infer_type(object_converter, value_type) override { raise(); }
  std::string to_string() const override { return "<throwing node>"; }
  std::string to_string(evaluation_context) const override { return "<throwing node in context>"; }
  value_container get_value(evaluation_context, value_type) const override { raise(); }
  std::list<node_type> get_list_value(evaluation_context) const override { raise(); }
  bool can_evaluate() const override { return true; }
  node_type evaluate(evaluation_context) const override { raise(); }
  bool static_evaluate(evaluation_context) const override { raise(); }
  bool require_object(evaluation_context) const override { return true; }
  bool bind(object_converter) override { raise(); }
  bool find_performance_data(evaluation_context, performance_collector &) override { raise(); }
};

parser throwing_parser(const char kind) {
  parser p;
  p.resulting_tree = std::make_shared<throwing_node>(kind);
  return p;
}
}  // namespace

TEST(WhereParserFailures, DeriveTypesReportsWhatEscaped) {
  for (const char kind : {'s', 'x'}) {
    parser p = throwing_parser(kind);
    const auto converter = std::make_shared<mock_object_converter>();
    EXPECT_FALSE(p.derive_types(converter)) << kind;
    // Whatever was thrown, the error names the tree it was thrown from.
    EXPECT_EQ(converter->get_error(), "Unhandled exception resolving types: <throwing node>") << kind;
  }
}

TEST(WhereParserFailures, BindReportsWhatEscaped) {
  parser std_failure = throwing_parser('s');
  const auto converter = std::make_shared<mock_object_converter>();
  EXPECT_FALSE(std_failure.bind(converter));
  EXPECT_EQ(converter->get_error(), "Bind exception: node exploded");

  parser other_failure = throwing_parser('x');
  const auto other = std::make_shared<mock_object_converter>();
  EXPECT_FALSE(other_failure.bind(other));
  EXPECT_EQ(other->get_error(), "Bind exception: <throwing node>");
}

TEST(WhereParserFailures, StaticEvalReportsWhatEscaped) {
  parser std_failure = throwing_parser('s');
  const auto context = std::make_shared<mock_evaluation_context>();
  EXPECT_FALSE(std_failure.static_eval(context));
  EXPECT_EQ(context->get_error(), "Unhandled exception static eval: node exploded");

  parser other_failure = throwing_parser('x');
  const auto other = std::make_shared<mock_evaluation_context>();
  EXPECT_FALSE(other_failure.static_eval(other));
  EXPECT_EQ(other->get_error(), "Unhandled exception static eval: <throwing node>");
}

TEST(WhereParserFailures, CollectPerfkeysReportsWhatEscaped) {
  for (const char kind : {'s', 'x'}) {
    parser p = throwing_parser(kind);
    const auto context = std::make_shared<mock_evaluation_context>();
    performance_collector collector;
    EXPECT_FALSE(p.collect_perfkeys(context, collector)) << kind;
    EXPECT_EQ(context->get_error(), "Unhandled exception collecting performance data eval: <throwing node>") << kind;
    EXPECT_FALSE(collector.has_candidates()) << kind;
  }
}

TEST(WhereParserFailures, AFailedEvaluationIsUnsureNotACleanFalse) {
  // A thrown subterm must not collapse the expression to a sure `false`: that
  // reads as "did not match", and a warn/crit expression that could not be
  // evaluated would report OK. Unsure is what lets the caller answer UNKNOWN.
  parser std_failure = throwing_parser('s');
  const auto context = std::make_shared<mock_evaluation_context>();
  const value_container value = std_failure.evaluate(context);
  EXPECT_TRUE(value.is_unsure);
  EXPECT_FALSE(value.is_true());
  EXPECT_EQ(context->get_error(), "Evaluate exception: node exploded");

  parser other_failure = throwing_parser('x');
  const auto other = std::make_shared<mock_evaluation_context>();
  const value_container other_value = other_failure.evaluate(other);
  EXPECT_TRUE(other_value.is_unsure);
  EXPECT_FALSE(other_value.is_true());
  EXPECT_EQ(other->get_error(), "Evaluate exception: <throwing node>");
}

TEST(WhereParserFailures, ACleanEvaluationIsSure) {
  // The other half of the contract above: the unsure flag is the failure's
  // alone.
  parser p;
  ASSERT_TRUE(p.parse(make_factory(), "1 = 1"));
  const auto context = std::make_shared<mock_evaluation_context>();
  ASSERT_TRUE(p.derive_types(make_converter()));
  ASSERT_TRUE(p.bind(make_converter()));
  ASSERT_TRUE(p.static_eval(context));
  const value_container value = p.evaluate(context);
  EXPECT_FALSE(value.is_unsure);
  EXPECT_TRUE(value.is_true());
  EXPECT_FALSE(context->has_error()) << context->get_error();
}

TEST(WhereParserFailures, TreeRenderingAndRequireObjectPassThrough) {
  const parser p = throwing_parser('s');
  EXPECT_EQ(p.result_as_tree(), "<throwing node>");
  EXPECT_EQ(p.result_as_tree(make_context()), "<throwing node in context>");
  EXPECT_TRUE(p.require_object(make_context()));
}
