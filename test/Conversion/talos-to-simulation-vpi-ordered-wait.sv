// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

module top;
  event first, last;
  for (genvar i = 0; i < 2; i++) begin : g
    event middle;
  end
  initial wait_order (last, g[1].middle, first, g[0].middle, last);
endmodule

// CHECK-DAG: simulation.vpi_object.anchor [[FIRST:@[^ ]+]] {{.*}}"top.first"
// CHECK-DAG: simulation.vpi_object.anchor [[LAST:@[^ ]+]] {{.*}}"top.last"
// CHECK-DAG: simulation.vpi_object.anchor [[G0:@[^ ]+]] {{.*}}"top.g[0].middle"
// CHECK-DAG: simulation.vpi_object.anchor [[G1:@[^ ]+]] {{.*}}"top.g[1].middle"
// CHECK: simulation.statement.decl [[WAIT:[0-9]+]] in {{.*}} type 671
// CHECK: simulation.vpi_relation.decl <kind = statement, id = [[WAIT]] : i64> selector 71 iterate ordinal 0 to <kind = symbol, symbol = [[LAST]]>
// CHECK-NEXT: simulation.vpi_relation.decl <kind = statement, id = [[WAIT]] : i64> selector 71 iterate ordinal 1 to <kind = symbol, symbol = [[G1]]>
// CHECK-NEXT: simulation.vpi_relation.decl <kind = statement, id = [[WAIT]] : i64> selector 71 iterate ordinal 2 to <kind = symbol, symbol = [[FIRST]]>
// CHECK-NEXT: simulation.vpi_relation.decl <kind = statement, id = [[WAIT]] : i64> selector 71 iterate ordinal 3 to <kind = symbol, symbol = [[G0]]>
// CHECK-NEXT: simulation.vpi_relation.decl <kind = statement, id = [[WAIT]] : i64> selector 71 iterate ordinal 4 to <kind = symbol, symbol = [[LAST]]>
