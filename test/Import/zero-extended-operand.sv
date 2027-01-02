// RUN: talos -emit-talos %s | FileCheck %s

// IEEE 1800-2023 11.8.2: a signed operand of an unsigned expression is
// extended with zeros. The importer marks such a conversion. An assignment and
// a cast extend by the sign of their source (11.8.3) and have no mark, nor has
// a conversion that keeps the sign or whose operand is unsigned.
module top;
  byte narrow;
  bit [7:0] bits;
  bit [15:0] wide;
  int number;
  // CHECK-LABEL: hierarchical_name = "top.operand"
  // CHECK: talos.sv.expression.conversion {{.*}}zero_extends
  bit operand = wide == narrow;
  // CHECK-LABEL: hierarchical_name = "top.others"
  // CHECK-NOT: zero_extends
  bit [15:0] others = narrow;
  bit [15:0] cast_value = unsigned'(16'(narrow));
  bit same_sign = number == narrow;
  bit unsigned_operand = wide == bits;
endmodule
