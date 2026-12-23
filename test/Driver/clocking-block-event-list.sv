// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A clocking block in an event list stands for its clocking block event: the
// process resumes after the samples and the nonblocking updates of the clocking
// event. The other events of the list resume it where they occur, also when
// both occur in one time step (IEEE 1800-2023 9.4.2.1, 14.10).
module top;
  bit c, e, r; logic [3:0] d; int q;
  clocking cb @(posedge c); input d; endclocking
  clocking mb @(posedge c or negedge c); input d; endclocking
  string a1, a2, a3, a4, a5, a6, a7;
  always @(posedge c) q <= q + 1;
  // The block event sees the new sample and q, posedge e the old ones.
  always @(cb or posedge e) a1 = {a1, $sformatf(" %0t:%0d/%0d", $time, cb.d, q)};
  // The clock itself is in the list too: the edge first, then the block event.
  always @(cb or posedge c) a2 = {a2, $sformatf(" %0t:%0d", $time, q)};
  // A wait that starts at the clocking edge still meets its block event.
  initial forever begin
    @(posedge c);
    @(cb or posedge e) a3 = {a3, $sformatf(" %0t:%0d/%0d", $time, cb.d, q)};
  end
  initial forever @(mb, posedge e) a4 = {a4, $sformatf(" %0t:%0d/%0d", $time, mb.d, q)};
  task automatic t(output int n); @(posedge e or cb); n = q; endtask
  initial forever begin automatic int n; t(n); a5 = {a5, $sformatf(" %0t:%0d", $time, n)}; end
  initial begin repeat (3) @(cb or posedge e); a6 = {a6, $sformatf(" %0t:%0d", $time, q)}; end
  int nb = -1;
  always @(nb) a7 = {a7, $sformatf(" %0t:%0d", $time, nb)};
  initial #1 nb <= @(cb or posedge e) 7;
  initial begin
    #5 d = 1; c = 1;
    #5 c = 0; d = 2;
    #5 e = 1;
    #5 e = 0; d = 3;
    #5 c = 1; e = 1;       // e resumes first
    #5 c = 0; e = 0;
    #5 e = 1; #0 c = 1;    // e first
    #5 c = 0; e = 0;
    #5 c = 1; #0 e = 1;    // e after the edge, before the block event
    #5 $display("1%s\n2%s\n3%s\n4%s\n5%s\n6%s\n7%s", a1, a2, a3, a4, a5, a6, a7);
    $finish;
  end
endmodule

// CHECK: 1 5:x/1 15:x/1 25:x/1 25:3/2 35:3/2 35:3/3 45:3/3 45:3/4
// CHECK-NEXT: 2 5:0 5:1 25:1 25:2 35:2 35:3 45:3 45:4
// CHECK-NEXT: 3 5:x/1 25:3/2 35:3/3 45:3/3
// CHECK-NEXT: 4 5:x/1 10:1/1 15:1/1 25:1/1 25:3/2 30:3/2 35:3/2 35:3/3 40:3/3 45:3/3 45:3/4
// CHECK-NEXT: 5 5:1 15:1 25:1 25:2 35:2 35:3 45:3 45:4
// CHECK-NEXT: 6 25:1
// CHECK-NEXT: 7 5:7
