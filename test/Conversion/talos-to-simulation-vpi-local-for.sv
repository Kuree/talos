// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

module top;
  initial begin
    for (int i = 0; i < 2; i = i + 1) ;
    for (int i = 0; i < 3; i = i + 1) ;
  end
endmodule

// CHECK: simulation.statement.decl [[FOR0:[0-9]+]] in {{.*}} type 15 {{.*}}is_scope
// CHECK: simulation.statement.decl [[FOR1:[0-9]+]] in {{.*}} type 15 {{.*}}is_scope
// CHECK-DAG: simulation.vpi_local.decl [[LOCAL0:@[^ ]+]] {{.*}}within [[FOR0]] ordinal 0 {{.*}}debug "i"
// CHECK-DAG: simulation.vpi_local.decl [[LOCAL1:@[^ ]+]] {{.*}}within [[FOR1]] ordinal 0 {{.*}}debug "i"
// CHECK-DAG: simulation.vpi_expression.decl [[COND0:@[^ ]+]] {{.*}}type 39 {{.*}}owned_by <kind = statement, id = [[FOR0]] : i64> selector 71 handle ordinal 0 {{.*}}op_type = 20 : i32
// CHECK-DAG: simulation.vpi_expression.decl [[COND1:@[^ ]+]] {{.*}}type 39 {{.*}}owned_by <kind = statement, id = [[FOR1]] : i64> selector 71 handle ordinal 0 {{.*}}op_type = 20 : i32
// CHECK-DAG: simulation.vpi_relation.decl <kind = symbol, symbol = [[COND0]]> selector 97 iterate ordinal 0 to <kind = symbol, symbol = [[LOCAL0]]>
// CHECK-DAG: simulation.vpi_relation.decl <kind = symbol, symbol = [[COND1]]> selector 97 iterate ordinal 0 to <kind = symbol, symbol = [[LOCAL1]]>
