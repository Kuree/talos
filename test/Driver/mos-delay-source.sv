// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=SOURCE
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.rt && %t.rt | FileCheck %s

// The delay changes in the same time slot as the data. The switch samples
// the new value of lag at the transition and keeps that date (28.16).
// SOURCE-NOT: simulation.net.attach_delay_evaluator
// SOURCE: simulation.net.mos.attach_delay_source
// SOURCE-NOT: simulation.net.attach_delay_evaluator
// CHECK: 13 13 12
module top;
  parameter D = 2;
  bit drive;
  wire src = drive, a, b, c;
  int lag = 1, ta, tb, tc;
  function automatic int setting();
    return lag;
  endfunction
  nmos #(lag) direct(a, src, 1'b1);
  nmos #(setting()) indirect(b, src, 1'b1);
  nmos #(D) fixed_delay(c, src, 1'b1);
  always @(posedge a) ta = $time;
  always @(posedge b) tb = $time;
  always @(posedge c) tc = $time;
  initial begin
    #10 lag = 3;
    drive = 1;
    #1 lag = 7;
    #8 $display("%0d %0d %0d", ta, tb, tc);
    $finish(0);
  end
endmodule
