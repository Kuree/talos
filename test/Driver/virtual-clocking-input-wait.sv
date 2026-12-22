// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A wait, an event control and an always_comb that read a clocking input
// through a virtual interface react to the sampled value (IEEE 1800-2023
// 14.13), with the edge of the event control and not that of the clock.
interface ifc(input bit clk);
  logic [3:0] o;
  clocking cb @(posedge clk);
    input o;
    input part = o[2:1];
  endclocking
endinterface

class C;
  virtual ifc v;
  task run;
    @(v.cb.o) $display("class %0t %h", $time, v.cb.o);
  endtask
endclass

module top;
  bit clk;
  always #5 clk = !clk;
  ifc i(clk), j(clk);
  virtual ifc vi = i;
  C c = new;
  logic [3:0] comb;
  function automatic logic low();
    return vi.cb.o[0];
  endfunction
  always_comb comb = vi.cb.o;
  always @(comb) $display("comb %0t %h", $time, comb);
  initial begin
    i.o = 0;
    j.o = 0;
    #12 i.o = 1;
    #10 j.o = 2;
    #10 i.o = 6;
    #20 i.o = 7;
    #10 vi = j;
    #20 j.o = 9;
    #12 $finish(0);
  end
  initial begin
    wait (vi.cb.o == 1) $display("wait %0t", $time);
  end
  initial forever @(vi.cb.o) $display("change %0t %h", $time, vi.cb.o);
  initial forever @(negedge vi.cb.o[0]) $display("fall %0t", $time);
  initial forever @(vi.cb.part) $display("part %0t %h", $time, vi.cb.part);
  initial forever @(posedge low()) $display("call %0t", $time);
  initial begin
    #20 c.v = j;
    c.run();
  end
endmodule

// The raw signal changes at 0, 12, 22, 32, 52 and 82.
// CHECK-NOT: {{ (0|12|22|32|52|82) }}
// CHECK-DAG: change 5 0
// CHECK-DAG: comb 5 0
// CHECK-DAG: fall 5
// CHECK-DAG: part 5 0
// CHECK-DAG: wait 15
// CHECK-DAG: change 15 1
// CHECK-DAG: comb 15 1
// CHECK-DAG: call 15
// CHECK-DAG: class 25 2
// CHECK-DAG: change 35 6
// CHECK-DAG: comb 35 6
// CHECK-DAG: fall 35
// CHECK-DAG: part 35 3
// CHECK-DAG: change 55 7
// CHECK-DAG: comb 55 7
// CHECK-DAG: call 55
// The handle selects the other instance.
// CHECK-DAG: change 62 2
// CHECK-DAG: comb 62 2
// CHECK-DAG: fall 62
// CHECK-DAG: part 62 1
// CHECK-DAG: change 85 9
// CHECK-DAG: comb 85 9
// CHECK-DAG: call 85
// CHECK-DAG: part 85 0
