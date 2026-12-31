// RUN: talos -emit-sim %s -o - | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t.o3.native
// RUN: %t.o3.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.o3.bytecode
// RUN: %t.o3.bytecode | FileCheck %s

`timescale 1ns / 1ps

module derived_control(input wire clock, enable, data, output logic q);
  always @(posedge (clock & enable))
    q = data;
  specify
    (posedge clock => (q +: data)) = 2;
  endspecify
endmodule

module derived_conditional_control(input wire clock, enable, qualify, data,
                                   output logic q);
  always @(posedge (clock & enable))
    q = data;
  specify
    if (qualify) (posedge clock => (q +: data)) = 2;
  endspecify
endmodule

module specify_edge_procedural_derived_control;
  logic clock = 0;
  logic enable = 0;
  logic data = 0;
  logic q;
  logic conditional_clock = 0;
  logic conditional_enable = 0;
  logic conditional_qualify = 1'bx;
  logic conditional_data = 1;
  logic conditional_q;
  derived_control dut(clock, enable, data, q);
  derived_conditional_control conditional_dut(
      conditional_clock, conditional_enable, conditional_qualify,
      conditional_data, conditional_q);

  initial begin
    // The clock fall supersedes the first rise (30.5.3).
    #1 clock = 1;
    #1 clock = 0;
    #1 data = 1;
    enable = 1;
    #1 clock = 1;
    #1 $display("qualified-pending %b", q);
    #1.001 $display("qualified-done %b", q);

    clock = 0;
    enable = 0;
    data = 0;
    #1 clock = 1;
    #1 enable = 1;
    #0 $display("later-wake-pending %b", q);

    // The enable changed one tick after the declared clock edge. The
    // remaining tick still counts (30.5.3, 30.6). Let the fall arrive
    // before testing a same-time enable.
    #1.001;
    clock = 0;
    enable = 0;
    data = 1;
    #1 clock = 1;
    #0 enable = 1;
    #0 $display("same-time-pending %b", q);
    #2.001 $display("same-time-done %b", q);

    // IEEE 1800-2017 30.4.4.1 treats X as true, and 30.5.3 samples that path
    // condition with the source event, not with the later derived wake.
    #1 conditional_clock = 1;
    #0 conditional_qualify = 0;
    conditional_enable = 1;
    #0 $display("sampled-condition-pending %b", conditional_q);
    #2.001 $display("sampled-condition-done %b", conditional_q);
    $finish;
  end
endmodule

// SIM: simulation.timing_path.procedural.register
// SIM: simulation.suspend.observe
// SIM: simulation.ref.store_procedural_path
// CHECK: qualified-pending x
// CHECK-NEXT: qualified-done 1
// CHECK-NEXT: later-wake-pending 1
// CHECK-NEXT: same-time-pending 0
// CHECK-NEXT: same-time-done 1
// CHECK-NEXT: sampled-condition-pending x
// CHECK-NEXT: sampled-condition-done 1
