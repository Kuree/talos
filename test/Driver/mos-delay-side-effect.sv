// RUN: not talos -emit-sim %s -o %t 2>&1 | FileCheck %s

// The switch samples a delay during resolution (28.16). A function
// that writes design state cannot run in that read.
module top;
  int count;
  wire source = 1'b1, y;
  function automatic int setting();
    count++;
    return count;
  endfunction
  // CHECK: error: a MOS switch delay must be a read-only expression
  nmos #(setting()) g(y, source, 1'b1);
endmodule
