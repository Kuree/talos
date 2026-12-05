// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -I%resource_dir/include -c %t/pulse.c -o %t/pulse.o
// RUN: talos -O3 --vpi=off --native-scheduler=eval --mlir-timing %t/top.sv %t/pulse.o -o %t/native 2> %t.log
// RUN: %t/native | FileCheck %s --match-full-lines --implicit-check-not='leaf 2'
// RUN: FileCheck %s --check-prefix=PLAN < %t.log

// The context import switches to the leaf's scope to call its export
// (IEEE 1800-2023 35.5.3, lines 64220-64226). The export creates a posedge
// on the root at time 2 (9.4.2, lines 14750-14760). The Active port copy
// can see the final low value of that pulse before the Observed checks
// run (4.9.1 and 4.4.2.5, lines 3895-3901 and 3553-3557).
// CHECK: root 2
// CHECK-DAG: leaf 5
// CHECK-DAG: root 5
// CHECK-NEXT: done
// PLAN: talos observed kernels: kernels=0 members=0
// PLAN: talos periodic forwarding: aliases=0

//--- top.sv
module leaf(input logic clk);
  export "DPI-C" function write_clock;
  function automatic void write_clock();
    top.clk = 1;
    top.clk = 0;
  endfunction

  leaf_check: assert property (@(posedge clk) 1'b1) $display("leaf %0t", $time);
endmodule

module top;
  logic clk = 0;
  leaf u(clk);
  always #5 clk = ~clk;
  root_check: assert property (@(posedge clk) 1'b1) $display("root %0t", $time);

  import "DPI-C" context function void pulse();
  initial begin
    #2 pulse();
    #5 $display("done");
    $finish;
  end
endmodule

//--- pulse.c
#include "svdpi.h"
#include <assert.h>

extern void write_clock(void);

void pulse(void) {
  svScope scope = svGetScopeFromName("top.u");
  assert(scope);
  svScope previous = svSetScope(scope);
  assert(previous);
  write_clock();
  svSetScope(previous);
}
