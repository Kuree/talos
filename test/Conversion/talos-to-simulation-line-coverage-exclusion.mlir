// RUN: talos-opt %s --talos-sim-prepare-coverage \
// RUN:   | FileCheck %s --check-prefix=INVENTORY
// RUN: talos-opt %s --talos-sim-prepare-coverage \
// RUN:   --test-talos-print-coverage-schema -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=SCHEMA
// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(talos-sim-prepare-coverage,talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' \
// RUN:   | FileCheck %s --check-prefix=LOWER

!int = !talos.integral<32, true, false, 31 : 0, int>

module attributes {
  coverage.metrics = ["line"],
  coverage.config = "{\22exclude\22:[{\22metrics\22:[\22line\22],\22file\22:\22excluded.sv\22,\22reason\22:\22generated wrapper\22}]}"
} {
  simulation.design @coverage {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 7 in 0 initial hierarchy "top.initial"
    simulation.func @unit(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 7 : i64, entry_kind = 1 : i32}> {
      talos.sv.statement.expression_statement <{
          node_id = 10 : i64,
          source_range = !talos.source_range<"excluded.sv", 4, 3,
              "excluded.sv", 4, 7, "">}> {
        talos.sv.expression.integer_literal <{
            constant_value = "1", node_id = 11 : i64,
            semantic_type = !int}> {
        }
      }
      simulation.return
    }
  }
}

// The excluded obligation remains in the schema denominator inventory but is
// not executable and therefore cannot accumulate misleading hit counts.
// INVENTORY: coverage.line_point_count = 1 : i64
// INVENTORY-NOT: coverage.line_point_index
// INVENTORY-NOT: simulation.coverage.keepalive
// SCHEMA: line_point id=[[POINT:[1-9][0-9]*]] file=excluded.sv end_file=excluded.sv scope={{[1-9][0-9]*}} macro= range=4:3-4:7 phase=0 flags=0
// SCHEMA: exclusion entity=[[POINT]] metric=1 reason=generated wrapper
// LOWER-NOT: simulation.coverage.point_hit
// LOWER-NOT: talos.sv.statement
