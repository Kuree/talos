// RUN: talos-opt %s --talos-sim-prepare-coverage | FileCheck %s --check-prefix=INVENTORY
// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-coverage,talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s --check-prefix=LOWER
// RUN: talos-opt %s --talos-sim-prepare-coverage \
// RUN:   --test-talos-print-coverage-schema -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=SCHEMA

!int = !talos.integral<32, true, false, 31 : 0, int>

module attributes {
  coverage.metrics = ["line"]
} {
  simulation.design @coverage {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" source_definition "DUT"
    simulation.code_unit.decl 7 in 1 initial hierarchy "top.initial"

    simulation.func @unit(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 7 : i64, entry_kind = 1 : i32}> {
      talos.sv.statement.expression_statement <{
          node_id = 10 : i64,
          source_range = !talos.source_range<"coverage.sv", 4, 3,
              "coverage.sv", 4, 7, "">}> {
        talos.sv.expression.integer_literal <{
            constant_value = "1", node_id = 11 : i64,
            semantic_type = !int}> {
        }
      }
      talos.sv.statement.expression_statement <{
          macro_expansion_stack = [{
            definition = !talos.source_range<"nested-a.svh", 2, 1,
                "nested-a.svh", 2, 1, "">,
            invocation = !talos.source_range<"macro-a.svh", 1, 1,
                "macro-a.svh", 1, 5, "">,
            name = "M"
          }],
          node_id = 12 : i64,
          original_source_range = !talos.source_range<"macro-a.svh", 1, 1,
              "macro-a.svh", 1, 5, "M">,
          source_range = !talos.source_range<"coverage.sv", 4, 9,
              "coverage.sv", 4, 13, "M">}> {
        talos.sv.expression.integer_literal <{
            constant_value = "2", node_id = 13 : i64,
            semantic_type = !int}> {
        }
      }
      // This deliberately shares the expansion range and frontend node ID.
      // Its distinct definition range must still produce a distinct stable
      // point rather than a hash collision.
      talos.sv.statement.expression_statement <{
          macro_expansion_stack = [{
            definition = !talos.source_range<"nested-b.svh", 2, 1,
                "nested-b.svh", 2, 1, "">,
            invocation = !talos.source_range<"macro-a.svh", 1, 1,
                "macro-a.svh", 1, 5, "">,
            name = "M"
          }],
          node_id = 12 : i64,
          original_source_range = !talos.source_range<"macro-a.svh", 1, 1,
              "macro-a.svh", 1, 5, "M">,
          source_range = !talos.source_range<"coverage.sv", 4, 9,
              "coverage.sv", 4, 13, "M">}> {
        talos.sv.expression.integer_literal <{
            constant_value = "3", node_id = 14 : i64,
            semantic_type = !int}> {
        }
      }
      // This shares the invocation and expansion stack with the preceding
      // point but has a distinct fully original range. Its expansion stack is
      // intentionally attached only to the nested expression.
      talos.sv.statement.expression_statement <{
          node_id = 12 : i64,
          original_source_range = !talos.source_range<"macro-b.svh", 1, 1,
              "macro-b.svh", 1, 5, "M">,
          source_range = !talos.source_range<"coverage.sv", 4, 9,
              "coverage.sv", 4, 13, "M">}> {
        talos.sv.expression.integer_literal <{
            constant_value = "4",
            macro_expansion_stack = [{
              definition = !talos.source_range<"nested-b.svh", 2, 1,
                  "nested-b.svh", 2, 1, "">,
              invocation = !talos.source_range<"macro-a.svh", 1, 1,
                  "macro-a.svh", 1, 5, "">,
              name = "M"
            }],
            node_id = 15 : i64,
            semantic_type = !int}> {
        }
      }
      simulation.return
    }
  }
}

// INVENTORY: module attributes {
// INVENTORY-SAME: coverage.line_point_count = 4 : i64
// INVENTORY-SAME: runtime.coverage_schema_blob = array<i8:
// INVENTORY: simulation.scope.decl 1 parent 0 hierarchy "top" source_definition "DUT" coverage_id {{-?[1-9][0-9]*}}
// INVENTORY-COUNT-4: coverage.line_point_index = {{[0-3]}} : i64

// SCHEMA: scope id={{[1-9][0-9]*}} parent={{[1-9][0-9]*}} name=top kind=0 definition=DUT

// LOWER-LABEL: simulation.func @unit
// LOWER-COUNT-4: simulation.coverage.point_hit %arg0 if {{.*}}[{{[0-3]}}]
// LOWER-NOT: talos.sv.statement
