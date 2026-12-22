// RUN: talos -O1 --execution-tier=bytecode -Wno-index-oob -Wno-range-oob %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O1 --two-state --execution-tier=bytecode -Wno-index-oob -Wno-range-oob %s -o %t.two
// RUN: %t.two | FileCheck %s --check-prefix=TWO

// Before its first update a delayed driver is unknown only on the bits its
// target names (IEEE 1800-2023 6.7.1, 10.3.3): bits that a constant select
// leaves out, or that lie outside the declared range (11.5.1), stay z.
module gate(output wire [1:0] out, input wire [1:0] in);
  assign #5 out = ~in;
endmodule
module top;
  typedef struct { logic [3:0] x, y; } pair_t;
  wire [3:0] high, low, none, words [0:1], grid [1:0][0:1], port;
  wire [0:3] up;
  wire pair_t pair;
  assign #5 high[5:2] = 4'b0011;
  assign #5 low[-1 +: 3] = 3'b101;
  assign #5 none[7] = 1;
  assign #5 words[1] = 4'b0011;
  assign #5 grid[0][1][2:1] = 2'b10;
  assign #5 grid[1][5] = 4'b0011;
  assign #5 up[2 +: 4] = 4'b0110;
  assign #5 pair.y = 4'b0011;
  gate child(port[4:3], 2'b01);
  task show;
    $display("%b %b %b %b %b", high, low, none, words[0], words[1]);
    $display("%b %b %b %b", grid[1][0], grid[1][1], grid[0][0], grid[0][1]);
    $display("%b %b %b %b", up, pair.x, pair.y, port);
  endtask
  initial begin
    // CHECK: xxzz zzxx zzzz zzzz xxxx
    // CHECK-NEXT: zzzz zzzz zzzz zxxz
    // CHECK-NEXT: zzxx zzzz xxxx xzzz
    #4 show;
    // CHECK-NEXT: 11zz zz10 zzzz zzzz 0011
    // CHECK-NEXT: zzzz zzzz zzzz z10z
    // CHECK-NEXT: zz01 zzzz 0011 0zzz
    // TWO: 110{{[01]}} {{[01][01]}}10
    #2 show;
  end
endmodule
