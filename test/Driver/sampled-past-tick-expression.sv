// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.9.3: the history of an expression has its value at every
// tick of the clock, also at the ticks at which the procedure does not evaluate
// the call. A function is called with the sampled values at the tick (16.5.1).
module top;
  bit c;
  int n;
  int offset = 5;
  clocking cb @(posedge c);
    input #1step n;
  endclocking
  function automatic int square(input int x);
    return x * x;
  endfunction
  function automatic int moved();
    return n + offset;
  endfunction

  always @(posedge c)
    if (n[0]) begin
      $display("nested %0d", $past($past(n)));
      $display("stream %0d", $past(int'({>>{n}})));
      $display("rose %b changed %b", $rose(square(n)), $changed(square(n)));
      $display("module variables %0d", $past(moved()));
    end
  always @(cb)
    if (n[0]) begin
      $display("clocking input %0d", $past(cb.n));
      $display("clocking gate %0d", $past(n, 1, n != 2));
    end

  initial begin
    repeat (4) begin
      #1 c = 1;
      #1 c = 0;
      n++;
    end
    $finish(0);
  end
endmodule

// CHECK-DAG: nested 0
// CHECK-DAG: stream 0
// CHECK-DAG: rose 1 changed 1
// CHECK-DAG: module variables 5
// CHECK-DAG: clocking input 0
// CHECK-DAG: clocking gate 0
// CHECK: nested 1
// CHECK-NEXT: stream 2
// CHECK-NEXT: rose 1 changed 1
// CHECK-NEXT: module variables 7
// CHECK-NEXT: clocking input 2
// CHECK-NEXT: clocking gate 1
