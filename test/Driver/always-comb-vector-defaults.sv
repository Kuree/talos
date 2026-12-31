// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O0 %s -o %t.low && %t.low | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s

// Each default can wake the other block even when save is clear. Allow
// the peer to run before rearming (IEEE 1800-2023 4.7). The same pair must
// also propagate a persistent change when save is set.
// CHECK: 01 20 10 1
// CHECK-NEXT: 01 20 20 1
module top;
  logic [7:0] base, alternate, vector, pc;
  logic [1:0] mode;
  bit active, take, save, seen;
  always_comb begin
    mode = 3;
    if (active) mode = take ? 1 : 0;
    pc = save ? vector : base;
  end
  always_comb begin
    vector = base;
    if (mode == 1) vector = alternate;
  end
  always @(posedge vector[5]) seen = 1;
  initial begin
    base = 8'h10;
    alternate = 8'h20;
    #1 active = 1;
    take = 1;
    #1 $display("%b %h %h %b", mode, vector, pc, seen);
    save = 1;
    #1 $display("%b %h %h %b", mode, vector, pc, seen);
    $finish(0);
  end
endmodule
