// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.6.2: disabling a named block ends its activity; a block
// that is the whole statement of an initial procedure ends the procedure
// (9.2.1). The waiters below only write, but a disable can end them, so no
// generated eval body, which the scheduler could wake after the procedure
// has ended, runs them. After the disables at time 22 and the clears at time
// 30, later changes of q must not set x or y again. The procedure holding the
// inner block continues after it.
// CHECK: q=5 x=0 y=0 z=1

module native_initial_disabled_waiter;
  logic clk = 0;
  logic [7:0] q = 0;
  logic x = 0, y = 0, z = 0;
  always #5 clk = ~clk;
  always @(posedge clk) q = q + 8'd1;
  initial begin : waiter
    forever @(q) x = 1;
  end
  initial begin
    begin : inner
      forever @(q) y = 1;
    end
    z = 1;
  end
  initial begin
    #22 disable waiter;
    disable inner;
  end
  initial begin
    #30 x = 0;
    y = 0;
    #22 $display("q=%0d x=%b y=%b z=%b", q, x, y, z);
    $finish;
  end
endmodule
