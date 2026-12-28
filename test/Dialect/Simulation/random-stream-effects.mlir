// RUN: talos-opt --allow-unregistered-dialect --cse %s | FileCheck %s

// IEEE 1800-2023 18.13.4, 18.14: get_randstate() of the running process returns
// the state of the stream that its random calls draw from. A draw between two
// reads changes the state, and set_randstate() changes what is drawn next.
simulation.design @random_streams {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 initial hierarchy "top.streams"
  simulation.func private @streams(
      %context: !simulation.context {simulation.capture_kind = 0 : i32},
      %process: !simulation.process {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
    // CHECK-LABEL: @streams
    // CHECK: simulation.process.random_state
    %s0, %i0 = simulation.process.random_state %process
    // Nothing changes the stream between these two.
    // CHECK-NOT: simulation.process.random_state
    // CHECK: simulation.random.next
    %s1, %i1 = simulation.process.random_state %process
    %draw = simulation.random.next %context : (!simulation.context) -> i64
    // CHECK: simulation.process.random_state
    %s2, %i2 = simulation.process.random_state %process
    // CHECK: simulation.random.state
    %s3, %i3 = simulation.random.state %context : (!simulation.context) -> (i64, i64)
    // CHECK: simulation.process.set_random_state
    simulation.process.set_random_state %process, %s0, %i0
    // CHECK: simulation.random.state
    %s4, %i4 = simulation.random.state %context : (!simulation.context) -> (i64, i64)
    // CHECK: "test.use"
    "test.use"(%s0, %s1, %s2, %s3, %s4) : (i64, i64, i64, i64, i64) -> ()
    simulation.return
  }
}
