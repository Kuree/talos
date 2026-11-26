// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t 2> %t.timing
// RUN: FileCheck %s --check-prefix=PLAN < %t.timing
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.2.1: an initial procedure executes once, and its activity
// ceases when its statement has finished. Each waiting procedure below
// finishes, and later changes of q must not run any of it again: x, a, b and e
// would be set again after the last procedure clears them, and count and n
// would count every change of q. The third finishes without reaching its
// wait, the fourth after its loop exits, and the fifth waits on an event
// list. All five, and the blocking writer of q, run as generated eval bodies,
// which the scheduler wakes on every change of what they wait on.
// PLAN-NOT: withheld actor
// PLAN-COUNT-6: talos ranked memory: body=unit_{{[0-9]+}}.__talos_eval_body_0
// PLAN-NOT: withheld actor
// CHECK: q=5 x=0 count=1 a=0 b=0 e=0 n=2

module native_initial_finishes_after_wait;
  logic clk = 0;
  logic [7:0] q = 0;
  logic x = 0, a = 0, b = 0, e = 0, en = 0;
  int count = 0, n = 0;
  always #5 clk = ~clk;
  always @(posedge clk) q = q + 8'd1;
  initial begin
    @(q);
    x = 1;
  end
  initial begin
    @(q);
    count = count + 1;
  end
  initial begin
    if (en) @(q);
    a = 1;
  end
  initial begin
    while (n < 2) begin
      @(q);
      n = n + 1;
    end
    b = 1;
  end
  initial begin
    @(q or en);
    e = 1;
  end
  initial begin
    #22 x = 0;
    a = 0;
    b = 0;
    e = 0;
    #30 $display("q=%0d x=%b count=%0d a=%b b=%b e=%b n=%0d", q, x, count, a, b, e, n);
    $finish;
  end
endmodule
