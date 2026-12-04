// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

// IEEE 1800-2023 37.52 detail 2: vpiAlwaysOp and vpiEventuallyOp operands are
// the property, then the left and right range. It gives no rule for the 16.12
// forms always p and s_eventually p, which write no range; our reading is that
// they have only the property operand.
module top;
  bit clk, a;
  p1: assert property (@(posedge clk) always a);
  p2: assert property (@(posedge clk) s_eventually a);
  p3: assert property (@(posedge clk) always [1:2] a);
endmodule

// CHECK: simulation.vpi_expression.decl @[[ALWAYS:[^ ]+]] {{.*}}<{op_type = 90 : i32,
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[ALWAYS]]> selector 97 iterate ordinal 0 to <kind = storage, {{.*}}"a"}
// CHECK-NEXT: simulation.vpi_relation.decl {{.*}} selector 657 handle ordinal 0 to <kind = symbol, symbol = @[[ALWAYS]]>
// CHECK: simulation.vpi_expression.decl @[[EVENTUALLY:[^ ]+]] {{.*}}<{op_type = 91 : i32,
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[EVENTUALLY]]> selector 97 iterate ordinal 0 to <kind = storage, {{.*}}"a"}
// CHECK-NEXT: simulation.vpi_relation.decl {{.*}} selector 657 handle ordinal 0 to <kind = symbol, symbol = @[[EVENTUALLY]]>
// CHECK: simulation.vpi_expression.decl @[[RANGED:[^ ]+]] {{.*}}<{op_type = 90 : i32,
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[RANGED]]> selector 97 iterate ordinal 0 to <kind = storage, {{.*}}"a"}
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[RANGED]]> selector 97 iterate ordinal 1 to <kind = symbol,
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[RANGED]]> selector 97 iterate ordinal 2 to <kind = symbol,
