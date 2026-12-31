// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 4.4.2.2-4.4.2.4, 9.2.1, 10.4.2, 30.5: a delayed procedural
// specify path, level-sensitive path, or reference-argument write can wake an
// observer on a clock edge; clocked NBAs must not become visible before #0 or
// an event-time iff condition, while one-shot startup observers still allow
// guarded direct stores once they return.
// CHECK: edge0=5,6 two=5,6 task=5,6 alw0=5,6 alwnba=5,6
// CHECK-NEXT: level=5,6 reffn=5,6 iff=1,6 conflict=10 cont=5,6 dnba=6,6 net=5,6 gate=5,6
// CHECK-NEXT: mult=6,8 steady=0,108

`timescale 1ns/1ns

module dut_edge(input wire c, d, output logic y = 0);
  always @(posedge c) y = d;
  specify (posedge c => (y +: d)) = 4; endspecify
endmodule

module dut_mult(input wire c, d, output logic y = 0);
  always @(posedge c) y = d;
  specify (posedge c => (y +: d)) = 10; endspecify
endmodule

module dut_two(input wire c1, c2, d, output logic y = 0);
  always @(posedge c1 or posedge c2) y = d;
  specify
    (posedge c1 => (y +: d)) = 2;
    (posedge c2 => (y +: d)) = 4;
  endspecify
endmodule

module dut_level(input wire c, output logic y = 0);
  always @(c) y = c;
  specify (c => y) = 4; endspecify
endmodule

module dut_reffn(input wire c, d, output logic y = 0);
  function automatic void set_y(ref logic dst, input logic v);
    dst = v;
  endfunction
  always @(posedge c) set_y(y, d);
  specify (posedge c => (y +: d)) = 7; endspecify
endmodule

module dut_nba(input wire c, d, output logic y = 0);
  always @(posedge c) y <= d;
  specify (posedge c => (y +: d)) = 4; endspecify
endmodule

module dut_steady(input wire c, d, output logic y = 0);
  always @(posedge c) y = d;
  specify (posedge c => (y +: d)) = 2; endspecify
endmodule

module top;
  // 1. Edge-sensitive specify path + one-shot #0 observer at clock edge t=7.
  bit clk7 = 0, c1 = 0; int n1 = 5, old1 = -1; wire y1;
  dut_edge u1(c1, 1'b1, y1);
  always #7 clk7 = !clk7;
  always @(posedge clk7) n1 <= n1 + 1;
  initial begin #1; @(posedge y1); #0 old1 = n1; end
  initial #3 c1 = 1;

  // 2. Path delay equal to a multiple of the clock period (10 = 2 * 5).
  bit clk5 = 0, c2 = 0; int n2 = 5, old2 = -1; wire y2;
  dut_mult u2(c2, 1'b1, y2);
  always #5 clk5 = !clk5;
  always @(posedge clk5) n2 <= n2 + 1;
  initial begin @(posedge y2); #0 old2 = n2; end
  initial #5 c2 = 1;

  // 3. Two edge-sensitive paths to one destination.
  bit c3a = 0, c3b = 0; int n3 = 5, old3 = -1; wire y3;
  dut_two u3(c3a, c3b, 1'b1, y3);
  always @(posedge clk7) n3 <= n3 + 1;
  initial begin #1; @(posedge y3); #0 old3 = n3; end
  initial #3 c3b = 1;

  // 4. Observer inside a task.
  bit c4 = 0; int n4 = 5, old4 = -1; wire y4;
  dut_edge u4(c4, 1'b1, y4);
  always @(posedge clk7) n4 <= n4 + 1;
  task automatic obs_task();
    @(posedge y4);
    #0 old4 = n4;
  endtask
  initial begin #1; obs_task(); end
  initial #3 c4 = 1;

  // 5. Repeating always @(posedge y) with #0 and with NBA.
  bit c5 = 0; int n5 = 5, old5 = -1, n6 = 5, old6 = -1; wire y5;
  dut_edge u5(c5, 1'b1, y5);
  always @(posedge clk7) n5 <= n5 + 1;
  always @(posedge clk7) n6 <= n6 + 1;
  always @(posedge y5) begin #0 old5 = n5; end
  always @(posedge y5) old6 <= n6;
  initial #3 c5 = 1;

  // 6. Level-sensitive procedural specify path.
  bit c7 = 0; int n7 = 5, old7 = -1; wire y7;
  dut_level u7(c7, y7);
  always @(posedge clk7) n7 <= n7 + 1;
  initial begin #1; @(posedge y7); #0 old7 = n7; end
  initial #3 c7 = 1;

  // 7. Reference-argument function writing a procedural path output at #0.
  bit c8 = 0; int n8 = 5, old8 = -1; wire y8;
  dut_reffn u8(c8, 1'b1, y8);
  always @(posedge clk7) n8 <= n8 + 1;
  initial begin #1; @(posedge y8); #0 old8 = n8; end
  initial #0 c8 = 1;

  // 8. Procedural specify path NBA + event-time iff observer.
  bit c9 = 0; int n9 = 5, old9 = -1; wire y9;
  dut_nba u9(c9, 1'b1, y9);
  always @(posedge clk7) n9 <= n9 + 1;
  initial begin #1; @(posedge u9.y iff (n9 == 5)); old9 = 1; end
  initial #3 c9 = 1;

  // 9. #0 blocking write overwritten by clocked NBA.
  bit c10 = 0; int n10 = 5; wire y10;
  dut_edge u10(c10, 1'b1, y10);
  always @(posedge clk7) n10 <= 10;
  initial begin #1; @(posedge y10); #0 n10 = 20; end
  initial #3 c10 = 1;

  // 10. Delayed continuous assign, delayed NBA, net delay, gate delay.
  bit c11 = 0; int n11 = 5, old11 = -1; wire y11;
  assign #4 y11 = c11;
  always @(posedge clk7) n11 <= n11 + 1;
  initial begin #1; @(posedge y11); #0 old11 = n11; end

  int n12 = 5, old12 = -1; logic y12 = 0;
  always @(posedge c11) y12 <= #4 1'b1;
  always @(posedge clk7) n12 <= n12 + 1;
  initial begin #1; @(posedge y12); #0 old12 = n12; end

  int n13 = 5, old13 = -1; wire #4 y13 = c11;
  always @(posedge clk7) n13 <= n13 + 1;
  initial begin #1; @(posedge y13); #0 old13 = n13; end

  int n14 = 5, old14 = -1; wire y14;
  buf #4 g14(y14, c11);
  always @(posedge clk7) n14 <= n14 + 1;
  initial begin #1; @(posedge y14); #0 old14 = n14; end
  initial #3 c11 = 1;

  // 11. Guarded steady-state fusion after one-shot observer returns before clk.
  bit c15 = 0; wire y15; int seen15 = -1;
  int s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, s5 = 0, s6 = 0, s7 = 0;
  dut_steady u15(c15, 1'b1, y15);
  always @(posedge clk5) s0 <= s0 + 1;
  always @(posedge clk5) s1 <= s1 + 2;
  always @(posedge clk5) s2 <= s2 + 3;
  always @(posedge clk5) s3 <= s3 + 4;
  always @(posedge clk5) s4 <= s4 + 5;
  always @(posedge clk5) s5 <= s5 + 6;
  always @(posedge clk5) s6 <= s6 + 7;
  always @(posedge clk5) s7 <= s7 + 8;
  initial #1 c15 = 1;
  initial begin @(posedge y15); #0 seen15 = s0+s1+s2+s3+s4+s5+s6+s7; end

  initial begin
    #10;
    $display("edge0=%0d,%0d two=%0d,%0d task=%0d,%0d alw0=%0d,%0d alwnba=%0d,%0d",
             old1, n1, old3, n3, old4, n4, old5, n5, old6, n6);
    $display("level=%0d,%0d reffn=%0d,%0d iff=%0d,%0d conflict=%0d cont=%0d,%0d dnba=%0d,%0d net=%0d,%0d gate=%0d,%0d",
             old7, n7, old8, n8, old9, n9, n10, old11, n11, old12, n12, old13, n13, old14, n14);
    #16; // t=26: clk5 edges at 5, 15, 25 -> 3 cycles -> 3 * 36 = 108; mult y2 at 15 (n2: 5->6 at 5, 6->7 at 15, 7->8 at 25).
    $display("mult=%0d,%0d steady=%0d,%0d", old2, n2, seen15, s0+s1+s2+s3+s4+s5+s6+s7);
    $finish(0);
  end
endmodule
