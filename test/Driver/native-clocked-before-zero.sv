// RUN: talos -O3 -DTASK %s -o %t.task && %t.task | FileCheck %s
// RUN: talos -O3 -DFORK %s -o %t.fork && %t.fork | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read --debug-check-wakeups %s -o %t.read && %t.read | FileCheck %s

// The clocked body can run last in Active (IEEE 1800-2023 4.7). Its
// blocking write and display still precede #0 (4.4.2.2-3, 4.5), so the
// new wait misses the change (9.4.2), the second NBA wins (4.6(b)) and
// the second display runs before $finish (20.2).
module top;
  bit clk;
  int q, a, x, seen, hits;
  always #5 clk = !clk;
  always @(posedge clk) begin
    q <= q + 1;
    a = 1;
    x <= 1;
    $display("edge");
  end

`ifdef TASK
  task automatic observe;
    #0;
    x <= 2;
    seen = a;
  endtask
  always @(posedge clk) observe();
`elsif FORK
  always @(posedge clk) fork
    begin
      #0;
      x <= 2;
      seen = a;
    end
  join_none
`else
  always @(posedge clk) begin
    #0;
    x <= 2;
    seen = a;
    @(a) hits++;
  end
  always @(posedge clk) if ($time == 15) #0 $finish(0);
`endif
  initial #6 $display("%0d %0d %0d %0d", x, seen, hits, q);
  initial #23 $finish(0);
endmodule

// CHECK: edge
// CHECK-NEXT: 2 1 0 1
// CHECK-NEXT: edge
