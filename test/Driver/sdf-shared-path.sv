// RUN: cd %S && talos -emit-talos %s -o %t.mlir 2>%t.err
// RUN: FileCheck %s --check-prefix=IR < %t.mlir
// RUN: FileCheck %s --allow-empty --check-prefix=WARN < %t.err

`timescale 1ns / 1ns

module sdf_shared_path_cell(input wire a, b, output wire y);
  assign y = a | b;
  specify (a,b *> y) = 9; endspecify
endmodule

module sdf_shared_path;
  logic a, b;
  wire y;
  sdf_shared_path_cell dut(a, b, y);
  initial $sdf_annotate("Inputs/sdf-shared-path.sdf", dut);
endmodule

// IEEE 1800-2023 32.4.1: a one-port IOPATH must not alter b's shared path.
// IR: timing_port_pairs = [
// IR-SAME: timing_delay_fs = array<i64: 2000000>
// IR-SAME: timing_delay_fs = array<i64: 9000000>
// WARN-NOT: warning:
