// RUN: %target_clang %target_pic -c %S/Inputs/vpi-disable-target.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  task idle();
    #20;
  endtask
  for (genvar i = 0; i < 2; i++) begin : g
    initial begin : work
      #10;
    end
  end

  import "DPI-C" context function void inspect_disables();
  initial begin
    #1;
    disable g[1].work;
    disable idle;
    inspect_disables();
    $finish;
  end
endmodule

// CHECK-DAG: target=vpiNamedBegin top.g[1].work same=1
// CHECK-DAG: target=vpiTask top.idle same=1
