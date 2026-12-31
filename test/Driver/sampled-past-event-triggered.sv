// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 15.5.3, 16.5.1, 16.9.3: past values of event .triggered use
// the Postponed value from the strictly prior tick (catching #0 ->ev and NBA
// ->>ev triggers), while $sampled(ev.triggered) reads the current state.
module top;
  event ev;
  bit clk, other;
  int tick = 0;

  function automatic bit readPast();
    return $past(ev.triggered, 1, , @(posedge clk));
  endfunction

  assert property (@(posedge clk) $past(ev.triggered))
    $display("AP t=%0t", $time);
  else
    $display("AF t=%0t", $time);

  always @(posedge clk) begin
    $strobe("STR t=%0t p1=%b p2=%b", $time, $past(ev.triggered),
            $past(ev.triggered, 2));
    for (int i = 0; i < 1; i++)
      $display("ACT t=%0t cur=%b p1=%b fn=%b loop=%0d", $time,
               $sampled(ev.triggered), $past(ev.triggered), readPast(),
               $past(ev.triggered + i));
  end

  always @(posedge other)
    $display("CROSS t=%0t p=%b", $time, $past(ev.triggered, 1, , @(posedge clk)));

  initial begin
    // Tick 1 (t=1): #0 ->ev after posedge clk.
    #1 clk = 1; #0 ->ev;
    #1 clk = 0; other = 1;
    // Tick 2 (t=3): NBA ->>ev at posedge clk.
    #1 other = 0; clk = 1; ->>ev;
    #1 clk = 0;
    // Tick 3 (t=5): no trigger.
    #1 clk = 1;
    #1 clk = 0; other = 1;
    // Tick 4 (t=7): prior tick had no trigger, two ticks back had ->>ev.
    #1 other = 0; clk = 1;
    #1;
  end
endmodule

// CHECK: ACT t=1 cur=0 p1=0 fn=0 loop=0
// CHECK-NEXT: AF t=1
// CHECK-NEXT: STR t=1 p1=0 p2=0
// CHECK-NEXT: CROSS t=2 p=1
// CHECK-NEXT: ACT t=3 cur=0 p1=1 fn=1 loop=1
// CHECK-NEXT: AP t=3
// CHECK-NEXT: STR t=3 p1=1 p2=0
// CHECK-NEXT: ACT t=5 cur=0 p1=1 fn=1 loop=1
// CHECK-NEXT: AP t=5
// CHECK-NEXT: STR t=5 p1=1 p2=1
// CHECK-NEXT: CROSS t=6 p=0
// CHECK-NEXT: ACT t=7 cur=0 p1=0 fn=0 loop=0
// CHECK-NEXT: AF t=7
// CHECK-NEXT: STR t=7 p1=0 p2=1
