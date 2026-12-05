// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos \
// RUN:   '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

module top;
  task idle();
    #20;
  endtask
  for (genvar i = 0; i < 2; i++) begin : g
    initial begin : work
      #10;
    end
  end

  initial begin
    #1;
    disable g[1].work;
    disable idle;
  end
endmodule

// CHECK-DAG: simulation.vpi_object.anchor [[TASK:@[^ ]+]] {{.*}}"top.idle"
// CHECK-DAG: simulation.vpi_object.anchor [[G1:@[^ ]+]] {{.*}}"top.g[1]"
// CHECK: simulation.statement.decl [[BLOCK1:[0-9]+]] {{.*}}type 33 {{.*}}"work" {{.*}}simulation.vpi_anchor = [[G1]]
// CHECK: simulation.statement.decl [[DISABLE0:[0-9]+]] {{.*}}type 12
// CHECK: simulation.statement.decl [[DISABLE1:[0-9]+]] {{.*}}type 12
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[DISABLE0]] : i64> selector 102 handle ordinal 0 to <kind = statement, id = [[BLOCK1]] : i64>
// CHECK-DAG: simulation.vpi_relation.decl <kind = statement, id = [[DISABLE1]] : i64> selector 102 handle ordinal 0 to <kind = symbol, symbol = [[TASK]]>
