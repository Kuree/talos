// RUN: talos --std=1800-2023 --vpi=off -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 20.4.3 and 21.2.1.1 (LRM 41101–41107, 43301–43303).
// Check the strings before printing them so whitespace normalization cannot
// hide a misplaced padding byte.
module top;
  timeunit 1ns;
  timeprecision 1ps;
  time positive = 64'd9007199254740993;
  time one_and_a_quarter = 64'd125000000000;
  string integer_field, real_field, up, zero, ticks, positive_unit;

  initial begin
    $timeformat(-9, 2, " ns", 10);
    integer_field = $sformatf("%t", 2);
    real_field = $sformatf("%t", 0.5);
    if (integer_field != "   2.00 ns" || real_field != "   0.50 ns")
      $fatal(1, "bad padding: [%s] [%s]", integer_field, real_field);
    $display("padding exact");

    $timeformat(-15, 2, "", 2);
    up = $sformatf("%t", positive);
    zero = $sformatf("%t", 0);
    $display("up=%s zero=%s", up, zero);

    $timeformat(-12, 0, "", 0);
    ticks = $sformatf("%0t", positive);
    $display("ticks=%s", ticks);

    $timeformat(2, 2, " units", 0);
    positive_unit = $sformatf("%0t", one_and_a_quarter);
    $display("positive-unit=%s", positive_unit);
    $finish;
  end
endmodule

// CHECK: {{^padding exact$}}
// CHECK-NEXT: {{^up=9007199254740993000000\.00 zero=0\.00$}}
// CHECK-NEXT: {{^ticks=9007199254740993000$}}
// CHECK-NEXT: {{^positive-unit=1\.25 units$}}
