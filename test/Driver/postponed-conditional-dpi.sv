// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +DPI 2>&1 | FileCheck %s --check-prefix=DPI --implicit-check-not=kept
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s
// RUN: not %t +DPI 2>&1 | FileCheck %s --check-prefix=DPI --implicit-check-not=kept

// A potential call through foreign code cannot observe the private
// arguments of the report. Check the import when it runs (4.4.2.9).
// CHECK: initial 4
// CHECK-NEXT: report 7
// CHECK-NEXT: kept 4
// DPI: function 'f' calls impure DPI import 'abs' during $strobe
module top;
  import "DPI-C" context function int abs(input int n);
  export "DPI-C" function exported;
  function int step(int v); return v; endfunction
  function int exported(); return step.v; endfunction
  function automatic int f(input bit b);
    if (b) return abs(-1);
    return step(7);
  endfunction
  initial begin
    $display("initial %0d",step(4));
    $strobe("report %0d", f($test$plusargs("DPI")));
    #1 $display("kept %0d", step.v);
  end
endmodule
