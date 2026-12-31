// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// The prefix is larger than the array. Its last field changes at the same
// bit offset for a member store and a whole-record NBA (9.4.2, 10.4.2).
module top;
  typedef struct { real a, b; } Row;
  typedef struct { int prefix[20]; Row rows[3]; } Record;
  Record src, dst;
  bit clk;
  int hits;
  always @(posedge clk) dst <= src;
  always @(dst.rows[2].b) hits++;
  initial begin
    #1 src.rows[2].b = -0.0;
    #1 clk = 1;
    #1 clk = 0; $display("%0d", hits);
    src.rows[2].b = $bitstoreal(64'h7ff8000000000012);
    #1 clk = 1;
    #1 clk = 0; $display("%0d", hits);
    #1 clk = 1;
    #1 $display("%0d", hits);
  end
endmodule

// CHECK: 1
// CHECK-NEXT: 2
// CHECK-NEXT: 2
