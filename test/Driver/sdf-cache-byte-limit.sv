// RUN: %split-file %s %t
// RUN: cd %t && %test-talos --test-max-sdf-cache-bytes=64 -emit-talos design.sv -o - | FileCheck %s

// The cache bounds retained files. The last file still sets the delay (32.6).
// CHECK: talos.sv.symbol.timing_path
// CHECK-SAME: timing_delay_fs = array<i64: 3>

//--- design.sv
`timescale 1fs / 1fs
module sdf_resource_leaf(input wire source, output wire destination);
  assign destination = source;
  specify (source => destination) = 1; endspecify
endmodule
module sdf_aggregate_byte_resource;
  logic source;
  wire destination;
  sdf_resource_leaf dut(source, destination);
  initial begin
    $sdf_annotate("bytes-0.sdf", dut);
    $sdf_annotate("bytes-1.sdf", dut);
    $sdf_annotate("bytes-2.sdf", dut);
  end
endmodule
//--- bytes-0.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1fs)
  (CELL (CELLTYPE "sdf_resource_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH source destination (1))))))
//--- bytes-1.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1fs)
  (CELL (CELLTYPE "sdf_resource_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH source destination (2))))))
//--- bytes-2.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1fs)
  (CELL (CELLTYPE "sdf_resource_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH source destination (3))))))
