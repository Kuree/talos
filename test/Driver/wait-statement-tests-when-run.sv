// RUN: talos -O2 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.3: a wait statement tests its condition when the process
// runs. A value that is gone again when the process runs does not end the
// wait, one that is held until the process runs does, and of several waiters
// that one change wakes, a later one waits on when an earlier one has made the
// condition false.

module top;
  logic go = 0, a = 0, b = 0;
  int tokens = 0, more = 0;

  initial begin
    wait (go) $display("%0t signal", $time);
  end
  initial begin
    wait (a && !b) $display("%0t signals", $time);
  end
  for (genvar i = 0; i < 3; ++i) begin : taker
    initial begin
      wait (tokens) tokens = tokens - 1;
      $display("%0t token, left %0d", $time, tokens);
      wait (more > 1) more = more - 2;
      $display("%0t more, left %0d", $time, more);
    end
  end

  initial begin
    #1 go = 1; a = 1;
    go = 0; b = 1;
    #1 b = 0;
    a = 0;
    #1 go = 1; a = 1;
    #0 go = 0; a = 0;
    #1 tokens = 1;
    #1 tokens = 2;
    #1 more = 3;
    #1 more = 5;
    #1 $display("%0t end %0d %0d", $time, tokens, more);
  end
endmodule

// CHECK: 3 signal
// CHECK-NEXT: 3 signals
// CHECK-NEXT: 4 token, left 0
// CHECK-NEXT: 5 token, left 1
// CHECK-NEXT: 5 token, left 0
// CHECK-NEXT: 6 more, left 1
// CHECK-NEXT: 7 more, left 3
// CHECK-NEXT: 7 more, left 1
// CHECK-NEXT: 8 end 0 1
