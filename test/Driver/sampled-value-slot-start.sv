// RUN: talos -O3 --vpi=off --timescale=1ns/1ns %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O0 --native-scheduler=generic --timescale=1ns/1ns %s -o %t.gen
// RUN: %t.gen | FileCheck %s
// RUN: talos -O3 --vpi=full --timescale=1ns/1ns %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode --timescale=1ns/1ns %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1: a sampled value is fixed for a whole time step. It is
// the value from before the step, so it changes when the next step begins,
// also if that step writes nothing the expression reads.
module sub(input int p, output int seen);
  assign seen = p;
endmodule

module top;
  bit clk;
  always #5 clk = ~clk;
  int n;
  always @(posedge clk) n <= n + 1;

  // The step that changes n still has the old sample.
  bit differs;
  always_comb differs = n != $sampled(n);
  // A net that depends on its own sample changes once in each step (10.3.2).
  // An always_comb block does not wait for what it writes (9.2.2.2.1), also
  // when it reads an element of it.
  bit toggle, once;
  bit [3:0] bits;
  assign toggle = ~$sampled(toggle);
  always_comb once = ~$sampled(once);
  always_comb begin
    bits = 1;
    bits[3] = ~$sampled(bits[0]);
  end
  // Readers of a changed copy wake in the same step, also through a port.
  int y, port, edges;
  assign y = $sampled(n);
  sub s(.p($sampled(n) + 1), .seen(port));
  always @(posedge y[0]) edges++;
  // A selected element.
  int m[4];
  bit [1:0] i = 1;
  int element;
  always_comb element = $sampled(m[i]);

  // An event control that waits for several samples (9.4.2.2).
  int array[4], other[4];
  bit equal;
  always @* equal = $sampled(array == other);

  // CHECK: 5 n=1 differs=1 y=0 port=1 edges=0
  // CHECK-NEXT: 10 n=1 differs=0 y=1 port=2 edges=1
  // CHECK-NEXT: 15 n=2 differs=1 y=1 port=2 edges=1
  // CHECK-NEXT: 20 n=2 differs=0 y=2 port=3 edges=1
  // CHECK-NEXT: 25 n=3 differs=1 y=2 port=3 edges=1
  // CHECK-NEXT: 30 n=3 differs=0 y=3 port=4 edges=2
  always @(clk)
    $strobe("%0d n=%0d differs=%0d y=%0d port=%0d edges=%0d", $time, n,
            differs, y, port, edges);
  // CHECK-NEXT: element 0 0 7
  // CHECK-NEXT: equal 0 1 0
  // CHECK-NEXT: toggle 0 1 once 1 bits 1001
  initial begin
    automatic int first, same;
    automatic bit unset, unequal;
    #22 first = element;
    m[1] = 7;
    unset = equal;
    array[3] = 1;
    #0 same = element;
    #4 other[3] = 1;
    unequal = equal;
    #6 $display("element %0d %0d %0d", first, same, element);
    $display("equal %b %b %b", unset, equal, unequal);
    #1 $strobe("toggle %b %b once %b bits %b", $sampled(toggle), toggle, once,
               bits);
    #1 $finish(0);
  end
endmodule
