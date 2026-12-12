// RUN: talos --std=1800-2023 -O3 --native-scheduler=aot %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: FileCheck %s < %t.native.out
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | diff -u %t.native.out -
// RUN: talos --std=1800-2023 -emit-talos %s -o %t.talos.mlir
// RUN: talos-opt %t.talos.mlir --pass-pipeline='builtin.module(talos-sim-prepare,talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-merge-unit-outlines))' | FileCheck %s --check-prefix=SIM --implicit-check-not=simulation.control.enter --implicit-check-not=schedule.detached_controls
// RUN: talos --std=1800-2023 -O0 -emit-sim %s | FileCheck %s --check-prefix=FINAL --implicit-check-not=simulation.control.enter --implicit-check-not=schedule.detached_controls

module native_concurrent_sva;
  logic clk = 0;
  logic alternate_clk = 0;
  logic a = 0;
  logic b = 0;
  logic c = 0;

  default clocking cb @(posedge clk); endclocking

  // The label remains a stable assertion identity, but does not become a
  // procedural named-block activation that lives across clock waits.
  initial begin
    labeled_delay: restrict property (a ##2 b);
  end

  // Attempts start on two adjacent samples, exercising overlapping fixed
  // delay and repetition state in independent concurrent monitors.
  restrict property (a ##2 c);
  restrict property (a[*2] ##1 b);
  restrict property (a |=> b);
  restrict property (a |-> c);

  // An explicit clock is independent of the resolved default clock.
  restrict property (@(posedge alternate_clk) c);

  initial begin
    #1 begin a = 1; b = 0; c = 1; end
    #1 alternate_clk = 1;
    #1 alternate_clk = 0;

    // Default-clock samples one and two start overlapping attempts.
    #1 clk = 1;
    #1 clk = 0;
    #1 clk = 1;
    #1 clk = 0;

    // Samples three and four complete the two ##2 attempts.
    #1 begin a = 0; b = 1; end
    #1 clk = 1;
    #1 clk = 0;
    #1 clk = 1;
    #1 clk = 0;

    // Exercise misses as well as matches. Restrict is simulation-silent.
    #1 begin b = 0; c = 0; end
    #1 alternate_clk = 1;
    #1 alternate_clk = 0;
    #1 clk = 1;
    #1 clk = 0;
    #1 $display("restrict monitors completed");
    $finish;
  end
endmodule

// CHECK: restrict monitors completed
// SIM-DAG: simulation.assert.sampled_read
// SIM-DAG: simulation.assertion_path = "native_concurrent_sva.labeled_delay"
// SIM-DAG: simulation.assertion_target_id = {{[0-9]+}} : i64
// SIM-DAG: home_region = 8 : i32
// SIM-DAG: resume_region = 8 : i32
// SIM-DAG: simulation.ref.alloc
// SIM-DAG: arith.constant 2 : i64
// SIM-DAG: arith.constant 4 : i64
// SIM-DAG: simulation.ref.store
// FINAL-DAG: simulation.assertion_path = "native_concurrent_sva.labeled_delay"
// FINAL-DAG: home_region = 8 : i32
// FINAL-DAG: resume_region = 8 : i32
