// RUN: not talos -O3 %s -o %t 2>&1 | FileCheck %s --implicit-check-not=error: --implicit-check-not=simulation.call

module top;
  int x, d;
  function automatic int read();
    process p = process::self();
    if (x) p.suspend();
    return x;
  endfunction
  initial assign d = read();
endmodule

// CHECK: :7:12: error: cannot suspend a process from this function
