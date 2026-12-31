// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),test-talos-dpi-effects)' -o /dev/null 2>&1 | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-dpi-effects)' -o /dev/null 2>&1 | FileCheck %s --check-prefix=BEFORE

// IEEE 1800-2023 35.5.1.3: an import that is not context reads and writes no
// SystemVerilog data other than its arguments. A context import may call any
// export, in any scope svSetScope selects (35.5.3); it does not enable VPI.
// With VPI off, a context call reaches the design only through exports.

// An export that computes from constants keeps every import transparent.
// CHECK-LABEL: design @constant_export exports transparent
// CHECK-NEXT: call start: transparent
// CHECK-NEXT: call poll: transparent
// BEFORE-LABEL: design @constant_export exports transparent
// BEFORE: design @reading_export exports opaque
// BEFORE: design @waiting_export exports opaque
// An export that reads design state makes context calls opaque only.
// CHECK-LABEL: design @reading_export exports opaque read-only
// CHECK-NEXT: call start: may access design
// CHECK-NEXT: call poll: transparent
// An exported task may suspend the importing thread (35.5.1.5).
// CHECK-LABEL: design @waiting_export exports opaque may write
// CHECK-NEXT: call start: may access design
// CHECK-NEXT: call poll: transparent
// An export that reads a design queue stays read-only for cbValueChange (35.8, 38.36.1).
// CHECK-LABEL: design @queue_reading_export exports opaque read-only
// CHECK-NEXT: call start: may access design
// An export that only writes its own private subroutine_storage and a local queue stays read-only.
// CHECK-LABEL: design @local_static_and_queue_export exports opaque read-only
// CHECK-NEXT: call start: may access design
// An export that mutates a design queue may write.
// CHECK-LABEL: design @queue_writing_export exports opaque may write
// CHECK-NEXT: call start: may access design
// HDL can call the exported function too, also inlined (35.7). Its reads and
// writes of the static local leave the export read-only.
// CHECK-LABEL: design @called_static_local_export exports opaque read-only
// CHECK-NEXT: call start: may access design
// An export that writes a static local that another process waits for may write.
// CHECK-LABEL: design @awaited_static_local_export exports opaque may write
// CHECK-NEXT: call start: may access design
module {
  simulation.design @constant_export {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 function hierarchy "period"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %c = simulation.dpi.call "start" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 1 : i32}> : () -> !runtime.status
      %p = simulation.dpi.call "poll" id 2 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = false, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 2 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @period(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "get_period", dpi.export_id = 7 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>]
    } {
      %period = arith.constant 1000 : i32
      simulation.return %period : i32
    }
  }
  simulation.design @reading_export {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 function hierarchy "period"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %c = simulation.dpi.call "start" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 1 : i32}> : () -> !runtime.status
      %p = simulation.dpi.call "poll" id 2 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = false, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 2 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @period(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "get_period", dpi.export_id = 7 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>]
    } {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %period = simulation.ref.load %s : !simulation.ref<i32> -> i32
      simulation.return %period : i32
    }
  }
  simulation.design @waiting_export {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 task hierarchy "period"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %c = simulation.dpi.call "start" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 1 : i32}> : () -> !runtime.status
      %p = simulation.dpi.call "poll" id 2 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = false, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 2 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @period(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{
      code_unit_id = 3 : i64, entry_kind = 12 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "get_period", dpi.export_id = 7 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = []
    } {
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^done
    ^done:
      simulation.return
    }
  }
  simulation.design @queue_reading_export {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 0> design hierarchy "top.aq"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.ex"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %c = simulation.dpi.call "start" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @ex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "ex", dpi.export_id = 8 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>],
      simulation.hierarchical_name = "top.ex"
    } {
      %c0 = arith.constant 0 : i64
      %qref = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.queue<i32, 0>>
      %q = simulation.ref.load %qref : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %v = simulation.container.read %q, %c0 : (!simulation.queue<i32, 0>, i64) -> i32
      simulation.return %v : i32
    }
  }
  simulation.design @local_static_and_queue_export {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.ex.s" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.ex"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %c = simulation.dpi.call "start" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @ex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "ex", dpi.export_id = 9 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>],
      simulation.hierarchical_name = "top.ex"
    } {
      %c0 = arith.constant 0 : i64
      %c1 = arith.constant 1 : i32
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %old = simulation.ref.load %s : !simulation.ref<i32> -> i32
      %next = arith.addi %old, %c1 : i32
      simulation.ref.store %next to %s : i32, !simulation.ref<i32>
      %lq = simulation.container.create %c0 <{alignment = 1 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !simulation.queue<i32, 0>
      simulation.queue.push_back %next into %lq : !simulation.queue<i32, 0>, i32
      %v = simulation.container.read %lq, %c0 : (!simulation.queue<i32, 0>, i64) -> i32
      simulation.return %v : i32
    }
  }
  simulation.design @queue_writing_export {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 0> design hierarchy "top.aq"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.ex"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %c = simulation.dpi.call "start" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @ex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "ex", dpi.export_id = 10 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>],
      simulation.hierarchical_name = "top.ex"
    } {
      %c0 = arith.constant 0 : i64
      %c5 = arith.constant 5 : i32
      %qref = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.queue<i32, 0>>
      %q = simulation.ref.load %qref : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      simulation.container.write %q, %c0, %c5 : (!simulation.queue<i32, 0>, i64, i32) -> ()
      simulation.return %c5 : i32
    }
  }
  simulation.design @called_static_local_export {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.ex.s" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.ex"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %v = simulation.ref.load %s : !simulation.ref<i32> -> i32
      simulation.ref.store %v to %s : i32, !simulation.ref<i32>
      %r = simulation.call @ex(%ctx) : (!simulation.context) -> i32
      %c = simulation.dpi.call "start" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @ex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "ex", dpi.export_id = 11 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>],
      simulation.hierarchical_name = "top.ex"
    } {
      %c1 = arith.constant 1 : i32
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %c1 to %s : i32, !simulation.ref<i32>
      simulation.return %c1 : i32
    }
  }
  simulation.design @awaited_static_local_export {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.ex.s" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.ex"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.suspend.change %s to ^changed : !simulation.ref<i32>
    ^changed:
      %c = simulation.dpi.call "start" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "host.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @ex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "ex", dpi.export_id = 12 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>],
      simulation.hierarchical_name = "top.ex"
    } {
      %c1 = arith.constant 1 : i32
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %c1 to %s : i32, !simulation.ref<i32>
      simulation.return %c1 : i32
    }
  }
}
