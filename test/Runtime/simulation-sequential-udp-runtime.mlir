// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off require-bytecode=true},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | talos-translate --mlir-to-llvmir \
// RUN:   | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe --execution-tier=native | FileCheck %s
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s

// The first activation records X. The two later stores produce X->0 and 0->1;
// only the latter is an `r` row, proving previous-input state survives a real
// scheduler suspension in both tiers.
// CHECK: 1

!logic1 = !talos.integral<1, false, true, 0 : 0, logic>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @sequential_udp_runtime {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design
    simulation.code_unit.decl 9230000 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 9230001 in 0 continuous hierarchy "top.udp"
    simulation.code_unit.decl 9230002 in 0 initial hierarchy "top.stimulus"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 9230000 : i64}> attributes {simulation.lowered} {
      %input = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<1>>
      %out = simulation.context.driver %ctx[0] :
          !simulation.driver<!simulation.logic<1>>
      %net = simulation.context.net %ctx[0] :
          !simulation.net<!simulation.logic<1>>
      %udp = simulation.spawn @udp(%ctx, %out, %input) :
          !simulation.context, !simulation.driver<!simulation.logic<1>>,
          !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %stimulus = simulation.spawn @stimulus(%ctx, %input, %net) :
          !simulation.context, !simulation.ref<!simulation.logic<1>>,
          !simulation.net<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }

    simulation.func private @udp(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64},
        %input: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9230001 : i64}> attributes {
          schedule.primitive_name = "udp_rise",
          simulation.udp_metadata = #simulation.udp<name = "udp_rise", ports = ["out", "input"], portDirections = [2, 0], sequential = true, edgeSensitive = true, initValue = "1'b0",
                      rows = [#simulation.udp_row<inputs = "r", state = "?", output = "1", edge = true>]>,
          simulation.bindings = [
                      #simulation.argument_binding<path = "top.out", argument = 1, kind = lvalue_only, copyOut = false>,
                      #simulation.argument_binding<path = "top.input", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1 : i64, semantic_type = !logic1}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.out", referenced_symbol = @out, semantic_type = !logic1}> {}
        talos.sv.expression.empty_argument <{node_id = 3 : i64, semantic_type = !logic1}> {}
      }
      talos.sv.expression.named_value <{node_id = 4 : i64, referenced_path = "top.input", referenced_symbol = @input, semantic_type = !logic1}> {}
      simulation.return
    }

    simulation.func private @stimulus(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %input: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %net: !simulation.net<!simulation.logic<1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9230002 : i64}> attributes {simulation.lowered} {
      %first_tick = simulation.time.constant 1
      simulation.suspend.delay %first_tick to ^drive_zero
    ^drive_zero:
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      simulation.ref.store %zero to %input : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      %second_tick = simulation.time.constant 1
      simulation.suspend.delay %second_tick to ^drive_one
    ^drive_one:
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.ref.store %one to %input : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      %sample_tick = simulation.time.constant 1
      simulation.suspend.delay %sample_tick to ^sample
    ^sample:
      %value = simulation.net.read %net : !simulation.net<!simulation.logic<1>> -> !simulation.logic<1>
      %format = simulation.bytes.constant "%b"
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%format, %value) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !simulation.logic<1>
      simulation.return
    }
  }
}
