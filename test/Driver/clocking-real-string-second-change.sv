// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir && %t.vpir | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif && %t.vpif | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.2, 14.10, 14.11: a clocking block on a real or string
// variable sees a second change in the same time step, including in ##0 and in
// an event list.
module top;
  real rq;
  string sq;
  bit go, mark, other;
  default clocking cbr @(rq); endclocking
  clocking cbs @(sq); endclocking

  initial begin
    #5 rq = 1.0; sq = "a";
    #10 rq = 2.0; sq = "b";
    #10 $finish(0);
  end

  initial begin
    @(cbr);
    rq = 0.0;
    go = 1;
    @(cbr);
    $display("real %0t", $time);
  end

  initial begin
    @(go);
    mark <= 1;
    ##0;
    $display("zero %0t %b", $time, mark);
  end

  initial begin
    @(cbs);
    sq = "c";
    @(cbs);
    $display("str %0t", $time);
    sq = "d";
    @(cbs or other);
    $display("list %0t", $time);
  end
endmodule

// CHECK-DAG: zero 5 0
// CHECK-DAG: real 5
// CHECK-DAG: str 5
// CHECK-DAG: list 5
