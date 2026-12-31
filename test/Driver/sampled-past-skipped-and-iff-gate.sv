// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.9.3:
// - With both a clock iff and a bare gate, the gate is evaluated at the edge.
// - Skipped-branch procedural $past on hierarchical signals, fixed-array
//   reductions, and statically-bound dynamic container queries follows clock
//   ticks rather than call counts.
// - The iterator uses each past array element and the automatic bias is current.
module child(input bit c);
  int v;
  always @(negedge c) v = v + 1;
endmodule

module top;
  bit c;
  int x;
  always #5 c = !c;
  always @(negedge c) x = x + 1;

  child u(c);
  int a[3];
  always_comb for (int i = 0; i < 3; i++) a[i] = x;

  int q[$];
  always @(negedge c) q.push_back(1);

  int d[];
  initial d = new[3];
  always @(negedge c) #1 d[2] = x;

  always @(posedge c)
    if (x[0])
      $display("skip %0d: hier=%0d/%0d sum=%0d qsize=%0d dyn=%0d",
               x, $past(u.v), u.v, $past(a.sum()), $past(q.size()),
               $past(d[2]));

  // Plain clock iff + bare gate: en toggles blocking before c <= 1 NBA.
  bit gc, ok = 1, en = 1;
  int gx;
  initial repeat (5) begin
    #1 gx++;
    #1 en = !en;
    gc <= 1;
    #1 gc = 0;
  end
  always @(posedge gc)
    $display("gate %0d", $past(gx, 1, en, @(posedge gc iff ok)));

  int total;
  always @(posedge c) begin
    automatic int bias = x;
    if (x[0])
      total += $past(a.sum() with (item + bias));
  end
  initial #47 $display("total %0d", total);

  initial #48 $finish(0);
endmodule

// CHECK: gate 0
// CHECK: gate 0
// CHECK: gate 2
// CHECK: gate 2
// CHECK: gate 4
// CHECK: skip 1: hier=0/1 sum=0 qsize=0 dyn=0
// CHECK: skip 3: hier=2/3 sum=6 qsize=2 dyn=2
// CHECK: total 18
