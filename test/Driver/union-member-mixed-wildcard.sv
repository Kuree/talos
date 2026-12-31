// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// In @*, a variable with any ordinary read widens to the whole variable
// (including X and Z transitions), while a variable read solely through a
// converting member keeps its converted comparison (7.3.1, 9.4.2.2).
module top;
  typedef union packed { logic [71:0] raw; bit [71:0] b; } U;
  U u;
  wire U n = u;
  event go;
  bit [1:0] other;
  int a, b, overlap, plain, joined;
  always @* a = $time + 100 * (u.b[65] | (u.raw[0] === 1'b1));
  always @* b = $time + 100 * ((n.raw[0] === 1'b1) | n.b[65] | go.triggered);
  always @* joined = $time + 100 * (|{n.b[65], n.raw[0]}[1:0]);
  always @* overlap = $time + 100 * (u.b[65] | (u.raw[65] === 1'b1));
  always @* plain = $time + 100 * (u.b[65] | other[0]);

  initial begin
    #1 u.raw = 0;
    #1 u.raw[65] = 1;
    #1 u.raw[65] = 0;
    #1 u.raw[65] = 'x;
    #1 u.raw[65] = 'z;
    #1 other[1] = 1;
    #1 $display("%0d %0d %0d %0d %0d", a, b, overlap, plain, joined);
    u.raw[0] = 'x;
    #1 u.raw[0] = 'z;
    #1 $display("%0d %0d", a, b);
    u.raw[65] = 1;
    #1 $display("%0d %0d", a, b);
  end
  // CHECK: 5 5 5 6 5
  // CHECK-NEXT: 8 8
  // CHECK-NEXT: 109 109
endmodule
