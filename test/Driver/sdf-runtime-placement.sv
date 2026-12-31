// RUN: talos -emit-slang %s -o - | FileCheck %s
// RUN: talos -emit-sim %s -o - | FileCheck %s --check-prefix=TARGET

`timescale 1ns / 1ns
module sdf_runtime_cell(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 1; endspecify
endmodule

module sdf_runtime_placement(output wire y);
  bit a;
  sdf_runtime_cell u(a, y);
  initial #1 a = 1;

  initial
    if (0)
      $sdf_annotate("Inputs/sdf-aot-static.sdf");
  initial begin
    #0 $sdf_annotate("Inputs/sdf-aot-static.sdf");
  end
  initial begin
    #0;
    $sdf_annotate("Inputs/sdf-aot-static.sdf");
  end
  initial begin
    repeat (1)
      $sdf_annotate("Inputs/sdf-aot-static.sdf");
  end
  initial begin
    if (1)
      $sdf_annotate("Inputs/sdf-aot-static.sdf");
  end
endmodule

// IEEE 1800-2023 32.9 (lrm-2023.txt:61498–61506): calls nested under
// timing or control flow execute at their procedural statement.
// CHECK-COUNT-5: sdf_runtime = {corner = 1 : i64, factor = "", interconnect = true, log = "", scope = "sdf_runtime_placement", source_corner = 1 : i64}
// The false branch is retained by Slang and removed from Simulation IR.
// TARGET-COUNT-4: simulation.file.sdf_annotate {{.*}}paths = [{{.*}}cell_type = "sdf_runtime_cell", {{.*}}input = "a", instance = "u", {{.*}}output = "y", precision = 1000000 : i64, registration = 1 : i64,{{.*}}}]
// TARGET-NOT: simulation.file.sdf_annotate
