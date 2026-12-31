// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A continuous assignment, including an input connection, evaluates when
// the operand changes (4.9.1, 10.3.2, 23.3.3). The time of evaluation makes
// even an extra evaluation visible.
module sink(input wire [31:0] stamp);
endmodule

module top;
  typedef union packed { bit [3:0] b; logic [3:0] raw; } U;
  U u;
  wire U n = u;
  function automatic int capture(bit x);
    return $time + 100 * x;
  endfunction
  wire [31:0] assigned;
  assign assigned = capture(u.b[2]);
  wire [31:0] declared = $time + 100 * n.b[3:2];
  sink s($time + 100 * u.b[2]);

  initial begin
    #1 u.raw = 0;
    #1 u.raw[2] = 'x;
    #1 u.raw[2] = 'z;
    #1 $display("%0d %0d %0d", assigned, declared, s.stamp);
    u.raw[2] = 1;
    #1 $display("%0d %0d %0d", assigned, declared, s.stamp);
    u.raw[2] = 'x;
    #1 u.raw[2] = 0;
    #1 $display("%0d %0d %0d", assigned, declared, s.stamp);
  end
  // CHECK: 0 0 0
  // CHECK-NEXT: 104 104 104
  // CHECK-NEXT: 5 5 5
endmodule
