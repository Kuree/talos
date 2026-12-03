// XFAIL: *
// RUN: %talos --std=1800-2023 --top=top --vpi=read -emit-slang %s -o - | FileCheck %s

// IEEE 1800-2023 37.57 detail 1: the vpiArgument iterator of a let expression
// returns its arguments in formal declaration order, with a formal's default
// value when the call omits it. Slang v12.2 binds every actual of a let call
// in AssertionInstanceExpression::fromLookup and then expands the call to the
// let body (source/ast/expressions/MiscExpressions.cpp), discarding the bound
// actuals; the expansion root keeps the let body syntax and source range
// (source/ast/Expression.cpp, InvocationExpression case). No public API
// recovers the call or its arguments, so the source IR cannot retain them.

let increment(int value) = value + 1;
let select_first(int first, int dependent = first + 2, int unused = 9) = first;

module top;
  int x = 3;
  int result;
  initial begin
    result = select_first(.unused(x), .first(x));
    result = select_first(.unused(x), .first(increment(x)));
  end
endmodule

// Each call keeps its declaration, its written range, and one bound actual per
// formal in declaration order: first, the dependent default, then unused.
// CHECK: sv.source.let_invocation <{declaration = {{[^,]+}}.select_first,
// CHECK-SAME: source_range = {{.*}}, 20, 14, {{.*}}, 20, 49,
// CHECK-NEXT: expression.named_value {{.*}}, 20, 46,
// CHECK: expression.binary_op
// CHECK: expression.named_value {{.*}}, 20, 35,
// CHECK: sv.source.let_invocation <{declaration = {{[^,]+}}.increment,
// CHECK-SAME: source_range = {{.*}}, 21, 46, {{.*}}, 21, 58,
