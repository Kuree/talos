// RUN: cd %S && not talos -emit-slang %s -o %t.mlir 2> %t.err
// RUN: FileCheck %s < %t.err
// RUN: test ! -e %t.mlir

module sdf_increment_overflow_cell(input wire source,
                                   output wire destination);
  timeunit 1fs;
  timeprecision 1fs;
  assign destination = source;
  specify (source => destination) = 9223372036854775800; endspecify
endmodule

module sdf_increment_underflow_cell(input wire source,
                                    output wire destination);
  timeunit 1fs;
  timeprecision 1fs;
  assign destination = source;
  specify (source => destination) = 5; endspecify
endmodule

module sdf_increment_overflow;
  timeunit 1fs;
  timeprecision 1fs;
  logic source;
  wire over_destination;
  wire under_destination;
  sdf_increment_overflow_cell over(source, over_destination);
  sdf_increment_underflow_cell under(source, under_destination);
  initial begin
    // A negative total clamps to zero, even with an INT64_MIN
    // increment (30.5.1). Only the positive overflow is an error.
    $sdf_annotate("Inputs/sdf-increment-overflow.sdf");
  end
endmodule

// CHECK: error: SDF INCREMENT makes the path delay too large
// CHECK-NOT: error:
