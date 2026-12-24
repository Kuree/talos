// RUN: talos-opt %s --split-input-file --verify-diagnostics

// IEEE 1800-2023 11.5.1: only a nonblocking update clips a selection that is
// wider than the value it selects from.

func.func @ref(%value: !simulation.ref<i8>, %low: i64) -> i12 {
  // expected-error @+1 {{overhanging result is only valid as an NBA destination}}
  %part = simulation.ref.dyn_extract %value from %low :
      (!simulation.ref<i8>, i64) -> !simulation.ref<i12>
  %read = simulation.ref.load %part : !simulation.ref<i12> -> i12
  return %read : i12
}

// -----

func.func @driver(
    %driver: !simulation.driver<!simulation.logic<8>>, %low: i64)
    -> !simulation.logic<12> {
  // expected-error @+1 {{overhanging result is only valid as an NBA destination}}
  %part = simulation.driver.dyn_extract %driver from %low :
      (!simulation.driver<!simulation.logic<8>>, i64) ->
      !simulation.driver<!simulation.logic<12>>
  %read = simulation.driver.read %part :
      !simulation.driver<!simulation.logic<12>> -> !simulation.logic<12>
  return %read : !simulation.logic<12>
}
