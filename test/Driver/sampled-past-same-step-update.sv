// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.9.3. A tick enters the visible history in
// the next time step. Simultaneous samples become visible together.
module top;
  bit c, c2;
  int x, z;
  wire [31:0] y = $past(x, 1, , @(posedge c));
  int yc;
  always_comb yc = $past(x, 1, , @(posedge c));

  // Two samplers firing in the same time slot must update together before
  // waking a reader that consumes both.
  int dual_runs, dual_sum;
  always_comb begin
    dual_sum = $past(x, 1, , @(posedge c)) + $past(z, 1, , @(posedge c2));
    dual_runs++;
  end

  // A sample changes only at the beginning of an existing step.
  wire [31:0] sy = $sampled(x);

  int expected_at_tick;
  always @(posedge c)
    $display("tick %0t: y=%0d yc=%0d sy=%0d", $time, y, yc, sy);

  assert property (@(posedge c) y == expected_at_tick && yc == expected_at_tick)
    $display("assert %0t: pass y=%0d", $time, y);
  else
    $display("assert %0t: FAIL y=%0d exp=%0d", $time, y, expected_at_tick);

  initial begin
    expected_at_tick = 0;
    #5 begin c = 1; c2 = 1; end
    #1 #0 $display("after %0t: y=%0d yc=%0d dual=%0d/%0d sy=%0d", $time, y, yc,
                dual_sum, dual_runs, sy);
    #4 begin c = 0; c2 = 0; x = 10; z = 100; end
    #1 #0 $display("mid %0t: sy=%0d", $time, sy);
    #4 begin c = 1; c2 = 1; end
    #1 #0 $display("after %0t: y=%0d yc=%0d dual=%0d/%0d", $time, y, yc,
                dual_sum, dual_runs);
    #4 begin c = 0; c2 = 0; x = 20; z = 200; expected_at_tick = 10; end
    #5 begin c = 1; c2 = 1; end
    #5 begin c = 0; c2 = 0; x = 30; z = 300; expected_at_tick = 20; end
    #5 begin c = 1; c2 = 1; end
  end

  final $display("end %0t: y=%0d yc=%0d dual=%0d/%0d sy=%0d", $time, y, yc,
                 dual_sum, dual_runs, sy);
endmodule

// CHECK: tick 5: y=0 yc=0 sy=0
// CHECK-NEXT: assert 5: pass y=0
// CHECK-NEXT: after 6: y=0 yc=0 dual=0/1 sy=0
// CHECK-NEXT: mid 11: sy=10
// CHECK-NEXT: tick 15: y=0 yc=0 sy=10
// CHECK-NEXT: assert 15: pass y=0
// CHECK-NEXT: after 16: y=10 yc=10 dual=110/2
// CHECK-NEXT: tick 25: y=10 yc=10 sy=20
// CHECK-NEXT: assert 25: pass y=10
// CHECK-NEXT: tick 35: y=20 yc=20 sy=30
// CHECK-NEXT: assert 35: pass y=20
// CHECK-NEXT: end 35: y=20 yc=20 dual=220/3 sy=30
