// XFAIL: *
// RUN: %talos --std=1800-2023 --top=top --vpi=read -emit-talos %s -o - | FileCheck %s

// IEEE 1800-2023 37.57 and 37.59: a let call is a let expr, and its
// vpiDecompile (37.59 detail 2) and location come from the call as written.
// Slang v12.2 expands a let call in place: the expansion root keeps the let
// body syntax and source range (source/ast/Expression.cpp, InvocationExpression
// case returns early "for cases like let decls that get expanded in place"),
// and an actual bound to a formal reports the formal's range in the body. No
// public API gives the written call, so neither its spelling nor its location
// reaches the source IR.

let increment(int value) = value + 1;

module top;
  int x = 3;
  int result;
  initial result = increment(x);
endmodule

// The expression standing for the call covers the written call, and its actual
// covers the written argument.
// CHECK: talos.sv.expression.assignment
// CHECK: talos.sv.expression.named_value {{.*}}referenced_path = "top.result"
// CHECK: talos.sv.expression.{{[a-z_]+}} <{{.*}}source_range = !talos.source_range<"{{[^"]*}}", 18, 20, "{{[^"]*}}", 18, 32,
// CHECK: talos.sv.expression.named_value {{.*}}referenced_path = "top.x"{{.*}}source_range = !talos.source_range<"{{[^"]*}}", 18, 30, "{{[^"]*}}", 18, 31,
