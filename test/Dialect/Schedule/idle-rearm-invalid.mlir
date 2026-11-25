// RUN: talos-opt %s --split-input-file --verify-diagnostics

// expected-error @+1 {{belongs on a simulation return}}
module attributes {schedule.eval.rearm_continuation = 1 : i32} {}

// -----

// expected-error @+1 {{requires a nonzero i32 continuation}}
module attributes {schedule.eval.rearm_continuation = 0 : i32} {}

// -----

// expected-error @+1 {{requires a nonzero i32 continuation}}
module attributes {schedule.eval.rearm_continuation = 18446744073709551616 : i128} {}
