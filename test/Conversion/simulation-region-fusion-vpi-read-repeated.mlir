// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=read},schedule-plan-combinational-statements{explain=true component-sections=true},talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true}))' -o /dev/null 2>&1 | FileCheck %s --check-prefix=REASON
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=read},schedule-plan-combinational-statements{component-sections=true},talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true}))' | FileCheck %s --check-prefix=READ
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off},schedule-plan-combinational-statements{component-sections=true},talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true}))' | FileCheck %s --check-prefix=OFF

// always_comb begin p = 0; p = a; end and always_comb y = p ^ b. A fused
// kernel runs both members when b changes, and the first one then stores p
// twice although a did not change (IEEE 1800-2023 9.2.2.2.1,
// lrm-2023.txt:14101-14106; 4.5, lrm-2023.txt:3797-3799). Under --vpi=read
// an application may watch p, and the pulse would call its cbValueChange
// (38.36.1, lrm-2023.txt:74046). With --vpi=off nothing observes p, and a
// compiler-internal p is invisible to VPI under --vpi=read too.
// REASON: statement component rejected: observable storage 2
// REASON: statement component rejected: observable net 0
// REASON: statement component rejected: toggle coverage on net 0

// READ-LABEL: simulation.design @pulse_then_mix
// READ-NOT: __talos_region_kernel_
// READ: simulation.spawn @pulse(
// READ-NEXT: simulation.spawn @mix(
// READ-NOT: __talos_region_kernel_
// READ-LABEL: simulation.design @internal_pulse
// READ: simulation.spawn @__talos_region_kernel_

// OFF-LABEL: simulation.design @pulse_then_mix
// OFF: simulation.spawn @__talos_region_kernel_
// OFF-LABEL: simulation.design @internal_pulse
// OFF: simulation.spawn @__talos_region_kernel_

module {
  simulation.design @pulse_then_mix {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "pulse"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "mix"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @pulse(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @mix(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @pulse(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      %zero = arith.constant false
      simulation.ref.store %zero to %p : i1, !simulation.ref<i1>
      %value = simulation.ref.load %a : !simulation.ref<i1> -> i1
      simulation.ref.store %value to %p : i1, !simulation.ref<i1>
      simulation.suspend.change %a to ^body : !simulation.ref<i1>
    }
    simulation.func @mix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %b = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %y = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      %pv = simulation.ref.load %p : !simulation.ref<i1> -> i1
      %bv = simulation.ref.load %b : !simulation.ref<i1> -> i1
      %x = arith.xori %pv, %bv : i1
      simulation.ref.store %x to %y : i1, !simulation.ref<i1>
      simulation.suspend.any %p, %b edges [0, 0] to ^body : !simulation.ref<i1>, !simulation.ref<i1>
    }
  }
}

// -----

module {
  simulation.design @internal_pulse {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design {simulation.internal_state}
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "pulse"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "mix"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @pulse(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @mix(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @pulse(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      %zero = arith.constant false
      simulation.ref.store %zero to %p : i1, !simulation.ref<i1>
      %value = simulation.ref.load %a : !simulation.ref<i1> -> i1
      simulation.ref.store %value to %p : i1, !simulation.ref<i1>
      simulation.suspend.change %a to ^body : !simulation.ref<i1>
    }
    simulation.func @mix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %b = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %y = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      %pv = simulation.ref.load %p : !simulation.ref<i1> -> i1
      %bv = simulation.ref.load %b : !simulation.ref<i1> -> i1
      %x = arith.xori %pv, %bv : i1
      simulation.ref.store %x to %y : i1, !simulation.ref<i1>
      simulation.suspend.any %p, %b edges [0, 0] to ^body : !simulation.ref<i1>, !simulation.ref<i1>
    }
  }
}

// -----

module {
  simulation.design @net_pulse {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.net.decl 0 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "pulse"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "mix"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @pulse(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @mix(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @pulse(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.context.driver %ctx[0] : !simulation.driver<i1>
      cf.br ^body
    ^body:
      %zero = arith.constant false
      simulation.driver.drive %p = %zero : !simulation.driver<i1>, i1
      %value = simulation.ref.load %a : !simulation.ref<i1> -> i1
      simulation.driver.drive %p = %value : !simulation.driver<i1>, i1
      simulation.suspend.change %a to ^body : !simulation.ref<i1>
    }
    simulation.func @mix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %b = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.context.net %ctx[0] : !simulation.net<i1>
      %y = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      %pv = simulation.net.read %p : !simulation.net<i1> -> i1
      %bv = simulation.ref.load %b : !simulation.ref<i1> -> i1
      %x = arith.xori %pv, %bv : i1
      simulation.ref.store %x to %y : i1, !simulation.ref<i1>
      simulation.suspend.any %p, %b edges [0, 0] to ^body : !simulation.net<i1>, !simulation.ref<i1>
    }
  }
}

// -----

module {
  simulation.design @toggle_net_pulse {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.net.decl 0 in 0 : i1 design {coverage.toggle_observable}
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "pulse"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "mix"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @pulse(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @mix(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @pulse(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.context.driver %ctx[0] : !simulation.driver<i1>
      cf.br ^body
    ^body:
      %zero = arith.constant false
      simulation.driver.drive %p = %zero : !simulation.driver<i1>, i1
      %value = simulation.ref.load %a : !simulation.ref<i1> -> i1
      simulation.driver.drive %p = %value : !simulation.driver<i1>, i1
      simulation.suspend.change %a to ^body : !simulation.ref<i1>
    }
    simulation.func @mix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %b = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.context.net %ctx[0] : !simulation.net<i1>
      %y = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      %pv = simulation.net.read %p : !simulation.net<i1> -> i1
      %bv = simulation.ref.load %b : !simulation.ref<i1> -> i1
      %x = arith.xori %pv, %bv : i1
      simulation.ref.store %x to %y : i1, !simulation.ref<i1>
      simulation.suspend.any %p, %b edges [0, 0] to ^body : !simulation.net<i1>, !simulation.ref<i1>
    }
  }
}
