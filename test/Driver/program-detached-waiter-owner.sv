// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 24.3, 24.7: a program ends when the threads of its initial
// procedures end, and $exit ends those threads. A nonblocking assignment with
// an event control is no thread: its pending update neither keeps its
// program running nor ends with it. Here program keep ends at time 0 with an
// update that never matures, and program leave exits with one pending; the
// simulation ends when program watch does, with the second update made.

// CHECK: r 1
// CHECK-NOT: late
module top;
  bit e, f, q, r;
  program keep;
    initial q <= @(posedge e) 1;
  endprogram
  program leave;
    initial begin
      r <= @(posedge f) 1;
      #1 $exit;
    end
  endprogram
  program watch;
    initial begin
      #3 f = 1;
      #1 $display("r %b", r);
    end
  endprogram
  initial #10 $display("late");
endmodule
