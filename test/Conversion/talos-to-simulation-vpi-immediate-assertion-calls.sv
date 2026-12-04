// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

// IEEE 1800-2023 37.55 gives every immediate assertion an expr, and 37.59 lists
// func call and sys func call as exprs. A call in the condition is the call
// occurrence that its executable code already has. time is integral (6.11.1),
// so $time and a time variable are operands too.
module top;
  logic [3:0] v;
  time t = 0;
  function automatic bit f(int a);
    return a != 0;
  endfunction
  initial begin
    i1: assert (f(1));
    i2: assert (v[1] && $countones(v) > 1);
    i3: assert ($time >= t);
  end
endmodule

// CHECK: simulation.statement.decl [[I1:[0-9]+]] {{.*}} name "i1"
// CHECK: simulation.statement.decl [[I2:[0-9]+]] {{.*}} name "i2"
// CHECK: simulation.statement.decl [[I3:[0-9]+]] {{.*}} name "i3"
// CHECK: simulation.vpi_call.decl @[[F:[^ ]+]] {{.*}} type 19 name "f" {{.*}} : i1 <{vpi_type = #simulation.vpi_type<kind = bit,
// CHECK: simulation.vpi_call.decl @[[COUNT:[^ ]+]] {{.*}} type 56 name "$countones" {{.*}} : i32 <{vpi_type = #simulation.vpi_type<kind = int,
// CHECK: simulation.vpi_call.decl @[[TIME:[^ ]+]] {{.*}} type 56 name "$time" {{.*}} : !simulation.logic<64> <{vpi_type = #simulation.vpi_type<kind = time,
// CHECK: simulation.vpi_relation.decl <kind = statement, id = [[I1]] : i64> selector 102 handle ordinal 0 to <kind = symbol, symbol = @[[F]]>
// CHECK: simulation.vpi_expression.decl @[[AND:[^ ]+]] {{.*}} owned_by <kind = statement, id = [[I2]] : i64> selector 102 handle ordinal 0 {{.*}}op_type = 26
// CHECK: simulation.vpi_expression.decl @[[GT:[^ ]+]] {{.*}} owned_by <kind = symbol, symbol = @[[AND]]> selector 97 iterate ordinal 1 {{.*}}op_type = 18
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = @[[GT]]> selector 97 iterate ordinal 0 to <kind = symbol, symbol = @[[COUNT]]>
// CHECK: simulation.vpi_expression.decl @[[GE:[^ ]+]] {{.*}} owned_by <kind = statement, id = [[I3]] : i64> selector 102 handle ordinal 0 {{.*}}op_type = 19
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[GE]]> selector 97 iterate ordinal 0 to <kind = symbol, symbol = @[[TIME]]>
// CHECK-NEXT: simulation.vpi_relation.decl <kind = symbol, symbol = @[[GE]]> selector 97 iterate ordinal 1 to <kind = storage, {{.*}}"t"}
