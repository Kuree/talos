// RUN: talos --std=1800-2023 --vpi=off -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 20.4.3 and 21.2.1.1 (LRM 41101–41104, 43301–43303).
// %t scales integral values into the chosen units and rounds at the
// requested decimal precision, preserving digits beyond binary64 precision.
module top;
  timeunit 1ns;
  timeprecision 1ps;
  time positive = 64'd9007199254740993;
  bit signed [63:0] negative = -64'sd9007199254740993;
  bit signed [63:0] minimum = 64'sh8000000000000000;
  bit [128:0] wide = 129'h1_00000000_00000000_00000000_00000001;
  logic [3:0] unknown = 4'bx001;
  string real_field, integer_field;

  initial begin
    $display("default=%0t", positive);
    $timeformat(-9, 0, "", 0);
    $display("same=%0t,%0t,%0t", positive, negative, minimum);
    $display("wide=%0t", wide);
    $display("unknown=%0t", unknown);
    $timeformat(-6, 3, " us", 0);
    $display("scaled=%0t,%0t", positive, negative);
    $timeformat(-8, 0, "", 0);
    $display("rounded=%0t,%0t,%0t,%0t,%0t,%0t", 25, 35, 995, 6, 5, -5);
    $timeformat(-9, 2, " ns", 10);
    real_field = $sformatf("%t", 0.5);
    integer_field = $sformatf("%t", 2);
    $display("real=[%s] small=[%s] widths=%0d,%0d", real_field,
             integer_field, real_field.len(), integer_field.len());
    $finish;
  end
endmodule

// CHECK:default=9007199254740993000
// CHECK-NEXT:same=9007199254740993,-9007199254740993,-9223372036854775808
// CHECK-NEXT:wide=340282366920938463463374607431768211457
// CHECK-NEXT:unknown=X
// CHECK-NEXT:scaled=9007199254740.993 us,-9007199254740.993 us
// CHECK-NEXT:rounded=2,4,100,1,0,-0
// CHECK-NEXT:real=[ 0.50 ns] small=[ 2.00 ns] widths=10,10
