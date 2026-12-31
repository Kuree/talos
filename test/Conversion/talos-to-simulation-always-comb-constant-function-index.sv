// RUN: talos -emit-sim %s -o - | FileCheck %s --check-prefix=FOUR
// RUN: talos --two-state -emit-sim %s -o - | FileCheck %s --check-prefix=TWO

// IEEE 1800-2023 13.4.3: a constant function call is evaluated at
// elaboration time, so in four-state mode a select index or indexed part-select
// base computed from one is a constant expression (11.2.1) and its select a
// static prefix (11.5.3). Under --two-state, run-time index calls execute in
// two states without using four-state elaboration folds (6.3.1, 6.11.2), so
// always_comb watches the whole variable and suppresses self-retriggering.
// FOUR-LABEL: simulation.func private @unit_1(
// FOUR: simulation.ref.extract %arg1 from 0
// FOUR: simulation.ref.store
// FOUR: %[[READ1:.+]] = simulation.ref.extract %arg1 from 8
// FOUR-NEXT: simulation.suspend.change %[[READ1]]
// FOUR-LABEL: simulation.func private @unit_2(
// FOUR: %[[READ2:.+]] = simulation.ref.subelement %arg1{{\[\[}}0]]
// FOUR: simulation.ref.subelement %arg1{{\[\[}}2]]
// FOUR-NEXT: simulation.ref.store
// FOUR-NEXT: simulation.suspend.change %[[READ2]]
// TWO-LABEL: simulation.func private @unit_1(
// TWO: simulation.ref.extract %arg1 from 0
// TWO: simulation.ref.store
// TWO: simulation.suspend.change %arg1 {{.*}}schedule.procedural_event_wait
// TWO-LABEL: simulation.func private @unit_2(
// TWO: %[[READ2T:.+]] = simulation.ref.subelement %arg1{{\[\[}}0]]
// TWO: simulation.ref.subelement %arg1{{\[\[}}2]]
// TWO-NEXT: simulation.ref.store
// TWO: simulation.suspend.change %{{.+}} {{.*}}schedule.procedural_event_wait

module top;
  function automatic int ix(int i);
    return i;
  endfunction
  logic [31:0] p;
  logic [7:0] w[0:3];
  always_comb p[ix(0)*8 +: 8] = p[ix(1)*8 +: 8] + 1;
  always_comb w[ix(1) + 1] = w[ix(0) * 1] + 2;
endmodule
