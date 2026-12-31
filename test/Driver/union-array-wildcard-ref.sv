// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The call names u[1] as a whole. Its changes still count alongside a
// converted read of u[0] (7.3.1, 9.4.2.2).
module top;
  typedef union packed { bit [3:0] b; logic [3:0] raw; } U;
  U u[2];
  int t;
  function automatic logic f(const ref U r);
    return r.raw[0];
  endfunction
  always @* t = $time + 100 * (u[0].b[2] | (f(u[1]) === 1'b1));
  initial begin
    #1 u[0].raw = 0; u[1].raw = 0;
    #1 u[1].raw[0] = 1;
    #1 $write("%0d ", t); u[0].raw[2] = 'x;
    #1 $write("%0d ", t); u[1].raw[0] = 0;
    #1 $display("%0d", t);
  end
  // CHECK: 102 102 4
endmodule
