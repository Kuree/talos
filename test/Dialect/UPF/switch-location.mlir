// RUN: talos-opt %s --split-input-file --verify-diagnostics -o %t
// RUN: talos-opt %t --split-input-file | FileCheck %s

// Keep the switch command's diagnostic location independent of its power
// domain declaration. The verifier requires an input supply for a switch
// location.
// CHECK: [[LOC:#loc[0-9]*]] = loc("switch.upf":11:5)
// CHECK: upf.domain @PD elements [] power @output on []
// CHECK-SAME: <{input = @rail, switch_location = [[LOC]]}>
module {
  upf.supply @rail names ["/top/rail"] writable = true
  upf.supply @output names ["/top/output"] writable = false
  upf.domain @PD elements [] power @output on [] <{input = @rail, switch_location = loc("switch.upf":11:5)}>
}

// -----

module {
  upf.supply @rail names ["/top/rail"] writable = true
  // expected-error @+1 {{switch conditions require an input supply root}}
  upf.domain @PD elements [] power @rail on [] <{switch_location = loc("switch.upf":11:5)}>
}
