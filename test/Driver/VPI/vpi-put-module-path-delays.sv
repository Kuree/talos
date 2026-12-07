// RUN: %target_clang %target_pic -c %S/Inputs/vpi-put-module-path-delays.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O1 --execution-tier=native %s %t.o -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 38.32 (LRM 73326–73329) defines vpi_put_delays. Check
// the rejection through vpi_chk_error (LRM 71060–71062, 71076–71087,
// 86060) and observe the same three-tick delay on both transitions.
// CHECK: before=13
// CHECK-NEXT: level=3 info=3 VPI delay writes are unavailable for this object
// CHECK-NEXT: after=23

module path_cell(input wire a, output wire y);
  timeunit 1ns; timeprecision 1ns;
  assign y = a;
  specify (a => y) = 3; endspecify
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit a;
  wire y;
  path_cell dut(a, y);
  import "DPI-C" context function void put_path_delays();

  always @(posedge y) $display("before=%0d", $time);
  always @(negedge y) if ($time >= 20) $display("after=%0d", $time);

  initial begin
    #10 a = 1;
    #5 put_path_delays();
    #5 a = 0;
    #12 $finish;
  end
endmodule
