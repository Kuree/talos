// RUN: %target_clang %target_pic -c %S/Inputs/release-reevaluates.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --vpi=full -O1 --native-scheduler=generic %s %t.o -o %t.generic
// RUN: %t.generic | FileCheck %s
// RUN: talos --vpi=full --execution-tier=bytecode %s %t.o -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 10.6.1, 10.6.2, 38.34: vpiReleaseFlag evaluates only the
// procedural assign that is active for the released variable.
module top;
  import "DPI-C" context function void force_value(string name, int value);
  import "DPI-C" context function void release_value(string name);
  logic [7:0] x, y;
  int calls;
  function automatic logic [15:0] stamp();
    calls++;
    return 16'h0101 * $time;
  endfunction

  initial begin
    assign {x, y} = stamp();
    #1 deassign x;
    #1 force_value("top.x", 99);
    #3 release_value("top.x");
    // CHECK: deassigned 99 0 1
    #1 $display("deassigned %0d %0d %0d", x, y, calls);

    // Time 6.
    assign {x, y} = stamp();
    #1 assign x = 17;
    force_value("top.x", 99);
    #1 release_value("top.x");
    // CHECK-NEXT: replaced 17 6 2
    $display("replaced %0d %0d %0d", x, y, calls);
    #1 $display("replaced %0d %0d %0d", x, y, calls);
    // CHECK-NEXT: replaced 17 6 2

    // Time 9: the shared assign still drives y.
    force_value("top.y", 99);
    #1 release_value("top.y");
    // CHECK-NEXT: kept 17 10 3
    #1 $display("kept %0d %0d %0d", x, y, calls);
  end
endmodule
