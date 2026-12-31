// RUN: %split-file %s %t
// RUN: cd %S/Inputs && talos -emit-slang %t/initializer.sv -o - | FileCheck %s --check-prefix=APPLIED
// RUN: talos -emit-slang %t/written.sv -o - | FileCheck %s --check-prefix=WRITTEN
// RUN: talos -emit-sim %t/written.sv -o - | FileCheck %s --check-prefix=TARGET

// IEEE 1800-2023 32.9 (lrm-2023.txt:61498–61506) accepts a string or
// integral filename expression.
// Annotation runs while elaborating, so a filename variable is accepted when
// its startup value is known: a static variable that nothing writes keeps its
// constant initializer.
// APPLIED: delay_fs = array<i64: 2000000, 3000000>
// APPLIED: sdf_compile_time_applied

// A filename that another process may write is resolved at execution.
// WRITTEN: sdf_runtime = {corner = 1 : i64, factor = "", interconnect = true, log = "", scope = "sdf_written_filename", source_corner = 1 : i64}
// TARGET: simulation.file.sdf_annotate
// TARGET-SAME: paths = [{{.*}}cell_type = "sdf_written_cell", {{.*}}input = "a", instance = "u", {{.*}}output = "y", precision = 1000000 : i64, registration = 1 : i64,{{.*}}}]

//--- initializer.sv
`timescale 1ns / 1ns
module sdf_delay_cell(input wire source, output wire destination);
  assign destination = source;
  specify
    (source => destination) = (9, 9);
  endspecify
endmodule
module sdf_variable_filename;
  logic source;
  wire destination;
  sdf_delay_cell dut(source, destination);
  string filename = "sdf-iopath-absolute.sdf";
  initial $sdf_annotate(filename, dut);
endmodule

//--- written.sv
`timescale 1ns / 1ns
module sdf_written_cell(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 1; endspecify
endmodule

module sdf_written_filename(output wire y);
  bit a;
  sdf_written_cell u(a, y);
  initial #1 a = 1;
  string filename = "runtime-selected.sdf";
  initial filename = "other.sdf";
  initial
    $sdf_annotate(filename);
endmodule
