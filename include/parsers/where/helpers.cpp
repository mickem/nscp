// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <parsers/where/helpers.hpp>
#include <str/format.hpp>
#include <str/xtos.hpp>

namespace parsers {
namespace where {
namespace helpers {
std::string type_to_string(const value_type type) {
  if (type == type_bool) return "bool";
  if (type == type_string) return "string";
  if (type == type_int) return "int";
  if (type == type_float) return "float";
  if (type == type_date) return "date";
  if (type == type_size) return "size";
  if (type == type_invalid) return "invalid";
  if (type == type_tbd) return "tbd";
  if (type >= type_custom) return "custom_" + str::xtos(type - type_custom);
  if (type >= type_custom_float) return "float_" + str::xtos(type - type_custom_float);
  if (type >= type_custom_string) return "string_" + str::xtos(type - type_custom_string);
  if (type >= type_custom_int) return "int_" + str::xtos(type - type_custom_int);
  return "unknown:" + str::xtos(type);
}

bool type_is_int(const value_type type) {
  return type == type_int || type == type_bool || type == type_date || type == type_size || (type >= type_custom_int && type < type_custom_int_end);
}
bool type_is_float(const value_type type) {
  return type == type_float || type == type_int || type == type_bool || type == type_date || type == type_size ||
         (type >= type_custom_int && type < type_custom_int_end) || (type >= type_custom_float && type < type_custom_float_end);
}
bool type_is_string(const value_type type) { return type == type_string || (type >= type_custom_string && type < type_custom_string_end); }

value_type get_return_type(const operators op, const value_type type) {
  if (op == op_inv) return type;
  if (op == op_binor) return type;
  if (op == op_binand) return type;
  return type_bool;
}
std::string operator_to_string(operators const &identifier) {
  if (identifier == op_and) return "and";
  if (identifier == op_or) return "or";
  if (identifier == op_eq) return "=";
  if (identifier == op_gt) return ">";
  if (identifier == op_lt) return "<";
  if (identifier == op_ge) return ">=";
  if (identifier == op_le) return "<=";
  if (identifier == op_in) return "in";
  if (identifier == op_nin) return "not in";
  if (identifier == op_binand) return "&";
  if (identifier == op_binor) return "|";
  if (identifier == op_like) return "like";
  if (identifier == op_not_like) return "not_like";
  if (identifier == op_ne) return "!=";
  if (identifier == op_inv) return "invert";
  if (identifier == op_not) return "not";
  if (identifier == op_regexp) return "regexp";
  if (identifier == op_not_regexp) return "not_regexp";
  return "?";
}

bool can_convert(const value_type src, const value_type dst) {
  if (src == type_invalid || dst == type_invalid) return false;
  if (dst == type_tbd) return false;
  if (src == type_tbd) return true;
  if (src == type_int && dst == type_float) return true;
  if (src == type_int && dst == type_string) return true;
  if (src == type_int && dst == type_bool) return true;
  if (src == type_int && dst == type_size) return true;
  if (src == type_float && dst == type_int) return true;
  if (src == type_float && dst == type_string) return true;
  if (src == type_float && dst == type_bool) return true;
  if (src == type_string && dst == type_int) return true;
  if (src == type_bool && dst == type_int) return true;
  if (src == type_string && dst == type_float) return true;
  if (src == type_bool && dst == type_float) return true;
  if (src >= type_custom_float && src < type_custom_float_end && dst == type_float) return true;
  if (src >= type_custom_int && src < type_custom_int_end && dst == type_int) return true;
  if (src >= type_custom_string && src < type_custom_string_end && dst == type_float) return true;
  if (src >= type_custom_string && src < type_custom_string_end && dst == type_int) return true;
  return false;
}

node_type add_convert_node(node_type subject, const value_type new_type) {
  const value_type type = subject->get_type();
  if (type == new_type) return subject;
  if (type != new_type && type != type_tbd) {
    node_type subnode = factory::create_conversion(subject);
    subnode->set_type(new_type);
    return subnode;
  }
  // Not same type, and new is tbd (so just digest the new type)
  subject->set_type(new_type);
  return subject;
}

// Move every item of a list into the float domain, for `float in (1, 2.5)`.
// False when it is no list, or an item is not a number.
bool make_float_list(const object_converter &converter, const node_type &list) {
  const std::list<node_type> items = list->get_list_value(converter);
  if (items.empty()) return false;
  for (const node_type &item : items) {
    if (!type_is_float(item->infer_type(converter, type_float))) return false;
  }
  list->set_type(type_float);
  return true;
}

bool is_comparison_operator(const operators op) { return op == op_eq || op == op_ne || op == op_lt || op == op_le || op == op_gt || op == op_ge; }

value_type infer_binary_type(const object_converter &converter, const operators op, node_type &left, node_type &right) {
  value_type rt = right->infer_type(converter);
  value_type lt = left->infer_type(converter);
  if (lt == type_multi || rt == type_multi) {
    if (lt == rt) return type_tbd;
    if (lt == type_multi)
      lt = left->infer_type(converter, rt);
    else
      rt = right->infer_type(converter, lt);
  }
  if (lt == rt) return lt;
  // A list has no value of its own to convert, so its items have to join a
  // float on the left one by one.
  if ((op == op_in || op == op_nin) && lt == type_float && make_float_list(converter, right)) return type_float;
  // Numbers win over text in comparisons: when one side is plainly numeric
  // and the other is a string, invite the string side into the float domain.
  // Nodes that can join re-type themselves - a string variable parses its
  // value per row, a quoted literal joins only when it parses as a number -
  // while everything else (summary strings, custom types with registered
  // converters) declines and falls through to the conversion rules below.
  // Quoted literals against string variables never get here (same type), so
  // `version < '8'` stays a lexical comparison.
  if (is_comparison_operator(op)) {
    if (lt == type_string && (rt == type_int || rt == type_float)) {
      lt = left->infer_type(converter, type_float);
    } else if (rt == type_string && (lt == type_int || lt == type_float)) {
      rt = right->infer_type(converter, type_float);
    }
  }
  if (lt == rt) return lt;
  if (type_is_float(lt) && type_is_int(rt)) rt = right->infer_type(converter, lt);
  if (type_is_float(rt) && type_is_int(lt)) lt = left->infer_type(converter, rt);
  if (lt == rt) return lt;
  if (rt == type_invalid || lt == type_invalid) return type_invalid;
  if (rt == type_tbd && lt == type_tbd) return type_tbd;
  if (converter->can_convert(rt, lt)) {
    right = add_convert_node(right, lt);
    return lt;
  }
  if (converter->can_convert(lt, rt)) {
    left = add_convert_node(left, rt);
    return rt;
  }
  // A comparison stuck between plain int and plain float means the int side
  // refused the float suggestion above (a fixed-type node such as a summary
  // counter). Compare in the float domain and wrap the int side (lossless),
  // instead of rounding the float operand into the int domain, which turned
  // `count > 2.5` into `count > 3`.
  if (is_comparison_operator(op)) {
    if (lt == type_int && rt == type_float) {
      left = add_convert_node(left, type_float);
      return type_float;
    }
    if (lt == type_float && rt == type_int) {
      right = add_convert_node(right, type_float);
      return type_float;
    }
  }
  if (can_convert(rt, lt)) {
    right = add_convert_node(right, lt);
    return lt;
  }
  if (can_convert(lt, rt)) {
    left = add_convert_node(left, rt);
    return rt;
  }
  converter->error("Cannot compare " + left->to_string() + " to " + right->to_string() + " (" + type_to_string(lt) + " to " + type_to_string(rt) + ")");
  return type_invalid;
}

bool is_lower(const operators op) { return op == op_le || op == op_lt; }
bool is_upper(const operators op) { return op == op_ge || op == op_gt; }

read_arg_type read_arguments(const evaluation_context &context, const node_type &subject, const std::string &default_unit) {
  std::list<node_type> list = subject->get_list_value(context);
  if (list.empty()) list.push_back(subject);
  long long value_int = 0;
  double value_float = 0.0;
  std::string unit = default_unit;
  std::list<node_type>::const_iterator cit;
  if (list.size() > 0) {
    cit = list.begin();
    // A converter turns this into the number a keyword is compared against.
    // Text that is not a number has none (string_value answers no-value), and
    // the bare accessors below would quietly read it as 0: `load != 'beta'`
    // became `load != 0`. Report it, so the check ends UNKNOWN instead.
    if ((*cit)->get_value(context, type_float).is_no_value) context->error("Not a number: " + (*cit)->to_string(context));
    value_int = (*cit)->get_int_value(context);
    value_float = (*cit)->get_float_value(context);
  }
  if (list.size() > 1) {
    ++cit;
    unit = (*cit)->get_value(context, type_string).get_string(unit);
  }
  return boost::make_tuple(value_int, value_float, unit);
}

double apply_byte_unit(const evaluation_context &context, const double number, const std::string &unit) {
  long long factor = 1;
  if (!str::format::byte_unit_factor(unit, factor)) {
    context->error("Invalid unit: " + unit + " (expected a percentage or a size: b, k, m, g, t, p or e, optionally followed by b)");
    return number;
  }
  return number * static_cast<double>(factor);
}
}  // namespace helpers
}  // namespace where
}  // namespace parsers
