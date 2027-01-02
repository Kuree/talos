// RUN: talos -emit-talos --std=1800-2023 %s | FileCheck %s --check-prefix=SLANG
// RUN: talos -emit-talos --std=1800-2017 %s | FileCheck %s --check-prefix=TALOS

module procedural_timing_import;
  event first_event;
  event second_event;
  logic lhs;
  logic rhs;

  initial begin
    fork
      lhs = rhs;
      rhs = lhs;
    join_none

    lhs = #1 rhs;
    lhs <= @(first_event) rhs;

    wait_order (first_event, second_event)
      lhs = 1'b1;
    else
      lhs = 1'b0;

    -> first_event;
    ->> #1 second_event;
  end
endmodule

// SLANG: talos.sv.statement.block <{{.*}}block_kind = 3 : i32
// SLANG: talos.sv.expression.assignment <{{.*}}assignment_kind = 0 : i32{{.*}}has_timing_control = true
// SLANG: talos.sv.expression.assignment <{{.*}}assignment_kind = 1 : i32{{.*}}has_timing_control = true
// SLANG: talos.sv.statement.wait_order <{{.*}}event_count = 2 : i64{{.*}}has_failure_action = true{{.*}}has_success_action = true
// SLANG: talos.sv.statement.event_trigger <{node_id
// SLANG: talos.sv.statement.event_trigger <{{.*}}has_timing_control = true{{.*}}is_nonblocking = true

// TALOS: talos.sv.statement.block <{{.*}}block_kind = 3 : i32
// TALOS: talos.sv.expression.assignment <{{.*}}assignment_kind = 0 : i32{{.*}}has_timing_control = true
// TALOS: talos.sv.expression.assignment <{{.*}}assignment_kind = 1 : i32{{.*}}has_timing_control = true
// TALOS: talos.sv.statement.wait_order <{{.*}}event_count = 2 : i64{{.*}}has_failure_action = true{{.*}}has_success_action = true
// TALOS: talos.sv.statement.event_trigger <{node_id
// TALOS: talos.sv.statement.event_trigger <{{.*}}has_timing_control = true{{.*}}is_nonblocking = true
