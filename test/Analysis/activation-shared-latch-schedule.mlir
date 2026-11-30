// RUN: talos-opt %s --test-talos-activation-regions='functions=producer_and_consumer,transform thread-control=true reaching-values=true order=true' -o %t.analyzed 2>&1 | FileCheck %s --check-prefix=PROOF
// RUN: talos-opt %s -o %t.original
// RUN: diff %t.original %t.analyzed
// RUN: talos-opt %s --mlir-print-op-on-diagnostic=false --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph,schedule-plan-combinational-statements{explain=true},talos-sim-materialize-compute-fusion))' -o %t 2>&1 | FileCheck %s --check-prefix=DEFAULT
// RUN: FileCheck %s --check-prefix=UNCHANGED --implicit-check-not="simulation.spawn @__talos_region_kernel" < %t

// Preparing a shared latch exposes a legal request/responder/consumer order
// without unrolling either loop. This proof is read-only: enabling the prepared
// schedule still requires a separate profitability decision by its consumer.
// PROOF: regions @producer_and_consumer valid=1
// PROOF: regions @transform valid=1
// PROOF: region order: acyclic
// Production clients retain their canonical CFG policy until prepared code
// generation passes the runtime performance gate.
// DEFAULT: statement scheduling rejected: termination
// UNCHANGED: simulation.spawn @producer_and_consumer
// UNCHANGED: simulation.spawn @transform

// A request producer and response consumer share an activation. A lowered
// early break merges the consumer loop latch and exit through SSA flags.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 1 : i32
} {
  simulation.design @address_then_result {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<8> design
    simulation.storage.decl 1 in 0 : !simulation.logic<16> design
    simulation.storage.decl 2 in 0 : !simulation.logic<16> design
    simulation.storage.decl 3 in 0 : !simulation.logic<16> design
    simulation.storage.decl 4 in 0 : !simulation.logic<1> design
    simulation.storage.decl 5 in 0 : !simulation.logic<16> design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "producer_and_consumer"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "transform"
    simulation.code_unit.decl 3 in 0 always hierarchy "sample"
    simulation.code_unit.decl 4 in 0 initial hierarchy "driver"
    simulation.code_unit.decl 5 in 0 always hierarchy "clock"
    simulation.code_unit.decl 6 in 0 root_initializer hierarchy "root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 6 : i64}> {
      %clock = simulation.context.storage %ctx[4] : !simulation.ref<!simulation.logic<1>>
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      simulation.ref.store %zero to %clock : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      %c = simulation.spawn @clock(%ctx) : !simulation.context -> !simulation.process
      %a = simulation.spawn @producer_and_consumer(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @transform(%ctx) : !simulation.context -> !simulation.process
      %s = simulation.spawn @sample(%ctx, %clock) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %d = simulation.spawn @driver(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @producer_and_consumer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %input = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<8>>
      %request = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.logic<16>>
      %response = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.logic<16>>
      %output = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.logic<16>>
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 2 : i32
      %eight = arith.constant 8 : i32
      %v = simulation.ref.load %input : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      %true = arith.constant true
      %empty = simulation.logic.constant 0 : i16, 0 : i16 : !simulation.logic<16>
      %byte_zero = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      %byte_one = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      %upper = simulation.logic.binary add %v, %byte_one : !simulation.logic<8>
      %pair = simulation.logic.concat %upper, %v : (!simulation.logic<8>, !simulation.logic<8>) -> !simulation.logic<16>
      simulation.ref.store %pair to %request : !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>
      simulation.ref.store %empty to %output : !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>
      cf.br ^loop(%zero : i32)
    ^loop(%i: i32):
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^element, ^dispatch(%zero, %zero : i32, i32)
    ^element:
      %offset = arith.muli %i, %eight : i32
      %res = simulation.ref.dyn_extract %response from %offset : (!simulation.ref<!simulation.logic<16>>, i32) -> !simulation.ref<!simulation.logic<8>>
      %r = simulation.ref.load %res : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      %out = simulation.ref.dyn_extract %output from %offset : (!simulation.ref<!simulation.logic<16>>, i32) -> !simulation.ref<!simulation.logic<8>>
      simulation.ref.store %r to %out : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      %equal = simulation.logic.compare eq %r, %byte_zero : (!simulation.logic<8>, !simulation.logic<8>) -> !simulation.logic<1>
      %stop = simulation.logic.is_true %equal : !simulation.logic<1>
      %keep_going = arith.xori %stop, %true : i1
      %tag = arith.extui %keep_going : i1 to i32
      cf.cond_br %stop, ^dispatch(%zero, %tag : i32, i32), ^increment
    ^increment:
      %next = arith.addi %i, %one : i32
      cf.br ^dispatch(%next, %tag : i32, i32)
    ^dispatch(%next_index: i32, %flag: i32):
      %again = arith.trunci %flag : i32 to i1
      cf.cond_br %again, ^loop(%next_index : i32), ^wait
    ^wait:
      simulation.suspend.any %input, %response edges [0, 0] to ^body : !simulation.ref<!simulation.logic<8>>, !simulation.ref<!simulation.logic<16>>
    }
    simulation.func @transform(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %request = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.logic<16>>
      %response = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.logic<16>>
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 2 : i32
      %eight = arith.constant 8 : i32
      %empty = simulation.logic.constant 0 : i16, 0 : i16 : !simulation.logic<16>
      %seed = simulation.packed.unflatten %empty : (!simulation.logic<16>) -> !simulation.packed_array<1 : 0 x !simulation.logic<8>>
      %initial = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      cf.br ^loop(%zero, %initial, %seed : i32, !simulation.logic<8>, !simulation.packed_array<1 : 0 x !simulation.logic<8>>)
    ^loop(%i: i32, %prefix: !simulation.logic<8>, %array: !simulation.packed_array<1 : 0 x !simulation.logic<8>>):
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^element, ^publish
    ^element:
      %offset = arith.muli %i, %eight : i32
      %req = simulation.ref.dyn_extract %request from %offset : (!simulation.ref<!simulation.logic<16>>, i32) -> !simulation.ref<!simulation.logic<8>>
      %q = simulation.ref.load %req : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      %value = simulation.logic.binary add %prefix, %q : !simulation.logic<8>
      %updated = simulation.array.insert_dynamic %value into %array[%i] : (!simulation.packed_array<1 : 0 x !simulation.logic<8>>, !simulation.logic<8>, i32) -> !simulation.packed_array<1 : 0 x !simulation.logic<8>>
      %next = arith.addi %i, %one : i32
      cf.br ^loop(%next, %value, %updated : i32, !simulation.logic<8>, !simulation.packed_array<1 : 0 x !simulation.logic<8>>)
    ^publish:
      %flat = simulation.packed.flatten %array : (!simulation.packed_array<1 : 0 x !simulation.logic<8>>) -> !simulation.logic<16>
      simulation.ref.store %flat to %response : !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>
      simulation.suspend.change %request to ^body : !simulation.ref<!simulation.logic<16>>
    }
    simulation.func @sample(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clock: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clock to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      %result = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.logic<16>>
      %sample = simulation.context.storage %ctx[5] : !simulation.ref<!simulation.logic<16>>
      %r = simulation.ref.load %result : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.nba.enqueue %r to %sample : (!simulation.logic<16>, !simulation.ref<!simulation.logic<16>>) -> ()
      cf.br ^wait
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %clock = simulation.context.storage %ctx[4] : !simulation.ref<!simulation.logic<1>>
      %delay = simulation.time.constant 1
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clock : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %next = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %next to %clock : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      cf.br ^wait
    }
    simulation.func @driver(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %input = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<8>>
      %output = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.logic<16>>
      %sample = simulation.context.storage %ctx[5] : !simulation.ref<!simulation.logic<16>>
      %fmt = simulation.bytes.constant "result %h sample %h"
      %channel = arith.constant 1 : i32
      %delay = simulation.time.constant 2
      simulation.suspend.delay %delay to ^step0
    ^step0:
      %read0 = simulation.ref.load %output : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      %sample0 = simulation.ref.load %sample : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.display %ctx to %channel(%fmt, %read0, %sample0) newline = true radix = <hex> flags = [0, 0, 0] : !simulation.bytes, !simulation.logic<16>, !simulation.logic<16>
      %value0 = simulation.logic.constant 7 : i8, 0 : i8 : !simulation.logic<8>
      simulation.ref.store %value0 to %input : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      simulation.suspend.delay %delay to ^step1
    ^step1:
      %read1 = simulation.ref.load %output : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      %sample1 = simulation.ref.load %sample : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.display %ctx to %channel(%fmt, %read1, %sample1) newline = true radix = <hex> flags = [0, 0, 0] : !simulation.bytes, !simulation.logic<16>, !simulation.logic<16>
      %value1 = simulation.logic.constant 0 : i8, 255 : i8 : !simulation.logic<8>
      simulation.ref.store %value1 to %input : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      simulation.suspend.delay %delay to ^step2
    ^step2:
      %read2 = simulation.ref.load %output : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      %sample2 = simulation.ref.load %sample : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.display %ctx to %channel(%fmt, %read2, %sample2) newline = true radix = <hex> flags = [0, 0, 0] : !simulation.bytes, !simulation.logic<16>, !simulation.logic<16>
      %value2 = simulation.logic.constant 255 : i8, 255 : i8 : !simulation.logic<8>
      simulation.ref.store %value2 to %input : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      simulation.suspend.delay %delay to ^step3
    ^step3:
      %read3 = simulation.ref.load %output : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      %sample3 = simulation.ref.load %sample : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.display %ctx to %channel(%fmt, %read3, %sample3) newline = true radix = <hex> flags = [0, 0, 0] : !simulation.bytes, !simulation.logic<16>, !simulation.logic<16>
      %value3 = simulation.logic.constant 255 : i8, 0 : i8 : !simulation.logic<8>
      simulation.ref.store %value3 to %input : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      simulation.suspend.delay %delay to ^step4
    ^step4:
      %read4 = simulation.ref.load %output : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      %sample4 = simulation.ref.load %sample : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.display %ctx to %channel(%fmt, %read4, %sample4) newline = true radix = <hex> flags = [0, 0, 0] : !simulation.bytes, !simulation.logic<16>, !simulation.logic<16>
      %value4 = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      simulation.ref.store %value4 to %input : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      simulation.suspend.delay %delay to ^step5
    ^step5:
      %read5 = simulation.ref.load %output : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      %sample5 = simulation.ref.load %sample : !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.display %ctx to %channel(%fmt, %read5, %sample5) newline = true radix = <hex> flags = [0, 0, 0] : !simulation.bytes, !simulation.logic<16>, !simulation.logic<16>
      %zero = arith.constant 0 : i32
      simulation.finish %ctx, %zero
      simulation.return
    }
  }
}
