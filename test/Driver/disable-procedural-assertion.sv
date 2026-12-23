// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A disable of a procedural concurrent assertion clears its pending instances
// and one of the outermost block of its procedure clears them all, whichever
// process executes it and also after the procedure has ended. A disable of an
// inner block clears none, and none ends an attempt that has matured (IEEE
// 1800-2023 16.14.6.4).

module leaf (
    input logic clock
);
  int labelled, other;
  logic one = 1;
  always @(posedge clock) begin : check
    first : assert property (one) labelled++;
    second : assert property (one) other++;
  end
endmodule

module top;
  logic clock = 0, one = 1;
  int count[10], edges;
  always #5 clock = ~clock;

  // The label of the only statement of a procedure that has ended.
  initial only : assert property (@(posedge clock) one) count[0]++;
  initial #0 disable only;

  // The outermost block of a procedure that has ended.
  initial begin : ended
    assert property (@(posedge clock) one) count[1]++;
  end
  initial #0 disable ended;

  // One of two labels.
  initial begin : pair
    left : assert property (@(posedge clock) one) count[2]++;
    right : assert property (@(posedge clock) one) count[3]++;
    #50;
  end
  initial #0 disable pair.left;

  // An inner block.
  initial begin : outer
    begin : inner
      assert property (@(posedge clock) one) count[4]++;
    end
    #50;
  end
  initial #0 disable outer.inner;

  // An attempt that has matured.
  initial matured : assert property (@(posedge clock) one ##1 one) count[5]++;
  initial #7 disable matured;

  // From a task that another process calls.
  initial called : assert property (@(posedge clock) one) count[6]++;
  task stop;
    disable called;
  endtask
  initial #0 stop;

  // The outermost block of a procedure that waits.
  initial begin : waits
    assert property (@(posedge clock) one) count[7]++;
    #50;
  end
  initial #0 disable waits;

  // Before the assertion is reached.
  initial begin : later
    #1;
    reached : assert property (@(posedge clock) one) count[8]++;
  end
  initial disable later.reached;

  // By no process.
  initial kept : assert property (@(posedge clock) one) count[9]++;

  // Of one instance of a module.
  leaf a (clock), b (clock);
  always @(posedge clock) begin
    #0 disable a.check.first;
    edges++;
    if (edges > 2) disable b.check;
  end

  initial begin
    // CHECK: 0 0 0 1 1 1 0 0 1 1
    #52 foreach (count[i]) $write("%0d ", count[i]);
    $display;
    // CHECK-NEXT: 0 5 2 2
    $display("%0d %0d %0d %0d", a.labelled, a.other, b.labelled, b.other);
    $finish(0);
  end
endmodule
