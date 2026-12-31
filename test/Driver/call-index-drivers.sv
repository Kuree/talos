// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Both a net declaration assignment and a port connection evaluate their
// right-hand sides at time zero and on changes (4.9.1, 10.3.1, 23.3.3).
module sink(input wire a, output wire y);
  assign y = a;
endmodule
module top;
  function automatic int ix(int n);
    $write("I");
    return n;
  endfunction

  bit [3:0] data;
  wire y, z;
  wire [3:0] src = data;
  wire x = data[ix(1)];
  sink u(data[ix(1)], y);
  sink v(src[ix(1)], z);
  initial begin
    #1 $display("%b%b%b", x, y, z);
    data = 2;
    #1 $display("%b%b%b", x, y, z);
    data = 0;
    #1 $display("%b%b%b", x, y, z);
    // CHECK: II000
    // CHECK-NEXT: {{^}}III111
    // CHECK-NEXT: {{^}}III000
  end
endmodule
