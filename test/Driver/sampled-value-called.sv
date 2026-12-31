// RUN: talos -O3 --vpi=off --timescale=1ns/1ns %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O0 --native-scheduler=generic --timescale=1ns/1ns %s -o %t.gen
// RUN: %t.gen | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode --timescale=1ns/1ns %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.9.3: r rises in time step 6 and falls in step 10,
// so $sampled(r) changes when steps 7 and 11 begin, where nothing writes r.
// The value of a continuous assignment (10.3.2), also of a port or a force
// (10.6.2), changes with it, and so does an event expression (9.4.2) or a
// condition (9.4.3, 16.12) whose functions read the sample.
module sub(input bit p, output bit seen);
  assign seen = p;
endmodule

module top;
  bit r, clk, q, other;
  bit [1:0] wide;
  int failed;
  wire net = $sampled(r);
  bit called, port, comb;
  logic forced;
  function automatic bit direct(); return $sampled(r); endfunction
  function automatic bit nested(int depth);
    return depth == 0 ? direct() : nested(depth - 1);
  endfunction
  assign called = nested(2);
  sub s(.p($sampled(r)), .seen(port));
  always_comb comb = $sampled(r);
  initial force forced = $sampled(r);
  assert property (@(posedge clk) disable iff (r && nested(1)) 1'b1 |=> 1'b0)
  else failed++;

  // CHECK: 0 00000
  // CHECK-NEXT: 7 event
  // CHECK-NEXT: 7 11111
  // CHECK-NEXT: 8 pulse
  // CHECK-NEXT: 9 select
  // CHECK-NEXT: 11 wait
  // CHECK-NEXT: 11 00000
  // CHECK-NEXT: 15 pulse
  initial begin
    @(posedge nested(3));
    $display("%0t event", $time);
    wait (!direct());
    $display("%0t wait", $time);
  end
  // The write of step 8 changes a sample that the process no longer waits for.
  initial forever begin
    @(posedge $sampled(q));
    $display("%0t pulse", $time);
    #3;
  end
  initial begin
    wait ($sampled(wide[1]));
    $display("%0t select", $time);
  end
  initial $monitor("%0t %b%b%b%b%b", $time, net, called, port, forced, comb);
  initial begin
    #5 clk = 1;
    #1 r = 1;
    #1 q = 1;
    #1 wide = 2; q = 0;
    #1 clk = 0;
    #1 r = 0; clk = 1;
    #1 other = 0;
    #3 clk = 0; q = 1;
    #1 other = 1;
    // CHECK-NEXT: failed 0
    #1 $display("failed %0d", failed);
    $finish(0);
  end
endmodule
