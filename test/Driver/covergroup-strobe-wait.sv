// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --native-scheduler=generic %s -o %t.gen
// RUN: %t.gen | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A covergroup with type_option.strobe samples in the Postponed region (IEEE
// 1800-2023 19.3), which cannot schedule an event in an earlier region of its
// time step (4.4.2.9). A wait on the coverage (9.4.3) wakes in the next time
// step, whatever begins that step, and no step is made for it. $monitor and
// $strobe show the new coverage in the step of the sample.

module top;
  bit clk, clk2;
  int v;
  covergroup G @(posedge clk);
    type_option.strobe = 1;
    coverpoint v { bins hit = {7}; }
  endgroup
  covergroup H @(posedge clk2);
    type_option.strobe = 1;
    coverpoint v { bins two = {2}; }
  endgroup
  G g = new;
  H h = new;
  function automatic real second();
    return h.get_inst_coverage();
  endfunction

  initial begin
    #1 wait (g.get_inst_coverage() == 100.0);
    $display("first %0t", $time);
    // The coverage is there: no sample is awaited.
    wait (g.get_inst_coverage() == 100.0);
    $display("again %0t", $time);
  end
  initial begin
    #1 wait (g.get_inst_coverage() > 0 && h.get_inst_coverage() > 0);
    $display("both %0t", $time);
  end
  always @(second())
    $display("event %0t", $time);
  // It waits until after the last time step.
  initial begin
    #1 wait (h.get_inst_coverage() > 0 && v == 9);
    $display("never %0t", $time);
  end
  initial $monitor("coverage %0.0f %0.0f at %0t", g.get_inst_coverage(),
                   h.get_inst_coverage(), $time);

  initial begin
    #2 v = 7;
    #1 clk = 1;
    #0 $display("sampled %0t", $time);
    #2 $display("next %0t", $time);
    #1 v = 2;
    #1 clk2 = 1;
    #2 v = 0;
    #2 clk = 0;
    #1 $monitoroff;
  end
  final $display("final %0.0f", h.get_inst_coverage());
endmodule

// CHECK: coverage 0 0 at 0
// CHECK-NOT: first
// CHECK: sampled 3
// CHECK-NEXT: coverage 100 0 at 3
// CHECK-DAG: next 5
// CHECK-DAG: first 5
// CHECK-DAG: again 5
// CHECK: coverage 100 100 at 7
// CHECK-DAG: both 9
// CHECK-DAG: event 9
// CHECK-NOT: never
// CHECK: final 100
