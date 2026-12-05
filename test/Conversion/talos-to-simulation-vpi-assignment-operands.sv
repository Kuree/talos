// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

module top;
  bit [7:0] n;
  bit src, v;
  wire w;
  assign w = 1'b0;
  initial begin
    n += 2;
    assign v = src;
    deassign v;
    force w = src;
    release w;
  end
endmodule

// CHECK-DAG: simulation.storage.decl [[SRC:[0-9]+]] {{.*}}"top.src"
// CHECK-DAG: simulation.storage.decl [[V:[0-9]+]] {{.*}}"top.v"
// CHECK: simulation.statement.decl [[COMPOUND:[0-9]+]] in {{.*}} type 3
// CHECK: simulation.statement.decl [[ASSIGN:[0-9]+]] in {{.*}} type 2
// CHECK: simulation.statement.decl [[DEASSIGN:[0-9]+]] in {{.*}} type 9
// CHECK: simulation.statement.decl [[FORCE:[0-9]+]] in {{.*}} type 16
// CHECK: simulation.statement.decl [[RELEASE:[0-9]+]] in {{.*}} type 50
// CHECK-DAG: owned_by <kind = statement, id = [[COMPOUND]] : i64> selector 82 handle ordinal 0 : i32 <{immutable_value = #simulation.frozen_constant<value = [2 : i32
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[ASSIGN]] : i64> selector 77 handle ordinal 0 to <kind = storage, id = [[V]] : i64>
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[ASSIGN]] : i64> selector 82 handle ordinal 0 to <kind = storage, id = [[SRC]] : i64>
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[DEASSIGN]] : i64> selector 77 handle ordinal 0 to <kind = storage, id = [[V]] : i64>
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[FORCE]] : i64> selector 77 handle ordinal 0 to [[NET:<kind = (net_identity|net), id = [0-9]+ : i64>]]
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[FORCE]] : i64> selector 82 handle ordinal 0 to <kind = storage, id = [[SRC]] : i64>
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[RELEASE]] : i64> selector 77 handle ordinal 0 to [[NET]]
