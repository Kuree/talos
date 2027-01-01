// RUN: cd %S/../Inputs/sdf && not talos -emit-slang %s -o %t.mlir 2> %t.err
// RUN: FileCheck %s < %t.err
// RUN: test ! -e %t.mlir

// Production application/folding (not parser coverage): IEEE 1800-2023
// 32.4/.5 require the typed exact exponent spelling to be converted at the
// destination precision, without an integer or a power of ten of the size of
// the exponent. The annotation stops at the first delay that is too large.
// SDFTest.cpp has the negative exponents.

// CHECK-COUNT-1: error: this SDF delay is too large
// CHECK-NOT: error:

`timescale 1fs / 1fs
module sdf_resource_leaf(input wire source, output wire destination);
  assign destination = source;
  specify (source => destination) = 1; endspecify
endmodule
module sdf_exponent_resource;
  logic source;
  wire destination;
  sdf_resource_leaf dut(source, destination);
  initial begin
    $sdf_annotate("exponent-resource.sdf", dut);
  end
endmodule
