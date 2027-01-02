// RUN: talos -emit-talos %s -o - | FileCheck %s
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

// IEEE 1800-2023 32.9: calls nested under
// timing or control flow execute at their procedural statement.
// CHECK-COUNT-5: sdf_runtime = {call = {{[0-4]}} : i32, log = ""}
// The false branch is retained by Slang and removed from Simulation IR.
// The path of u has registration 0, and each call reads the same objects.
// TARGET-COUNT-4: simulation.file.sdf_annotate {{.*}}call = {{[0-4]}} : i32, table = "{{[^"]*}}21:sdf_runtime_placement{{[^"]*}}16:sdf_runtime_cell{{[^"]*}}1:a0:1:y0:{{[^"]*"}}
// TARGET-NOT: simulation.file.sdf_annotate
