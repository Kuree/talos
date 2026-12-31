// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O0 %s -o %t.low && %t.low | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s

// The pulse can trigger an answer to a read made before the handoff.
// Choose the Active order in which the writer of g waits to rearm until
// the combinational work has run (IEEE 1800-2023 4.7, 9.4.2). It sees
// the first edge and the edge on the next rise of go, once each.
// CHECK: 1 1 1 1
// CHECK-NEXT: 0 0 0 2
module top;
  bit go, en, early, x, y, g, out, clk;
  int count;
  always @(posedge x) begin
    count++;
    g = ~g;
  end
  always_comb begin
    early = g;
    x = 0;
    if (go) x = 1;
    out = y ^ g;
  end
  always_comb begin
    y = 0;
    if (en && x) y = 1;
  end
  always #2 clk = ~clk;
  always @(posedge clk) go = ~go;
  initial begin
    #3 $display("%b %b %b %0d", early, out, g, count);
    #8 $display("%b %b %b %0d", early, out, g, count);
    $finish(0);
  end
endmodule
