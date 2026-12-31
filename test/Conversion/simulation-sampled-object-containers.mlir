// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-sampled-calls))' | FileCheck %s

// 16.5.1. Each read uses the traced copy of the receiver, including
// a container inside an aggregate and a container passed by reference.
!ctx = !simulation.context
!h = !simulation.class_handle<@C>
!word = !simulation.packed_array<79 : 0 x !simulation.logic<1>>
!record = !simulation.packed_struct<[
  #simulation.field<name = "x", type = i160, ordinal = 0, packedOffset = 0>]>
!bits = !simulation.packed_union<fields = [
  #simulation.field<name = "x", type = i8, ordinal = 0, packedOffset = 0>], isTagged = false>
!q = !simulation.queue<!word, 0>
!a = !simulation.dynamic_array<!record>
!m = !simulation.assoc_array<i32, !bits, false, false>
!array = !simulation.unpacked_array<0 : 1 x !q>
!struct = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = !a, ordinal = 0, packedOffset = 0>]>
!union = !simulation.unpacked_union<fields = [
  #simulation.field<name = "m", type = !m, ordinal = 0, packedOffset = 0>], isTagged = false>
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 always hierarchy "top"
    simulation.code_unit.decl 2 in 0 function hierarchy "read"
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @q of @C at 0 : !q <{is_static = false, is_weak = false}>
    simulation.class.field @a of @C at 1 : !a <{is_static = false, is_weak = false}>
    simulation.class.field @m of @C at 2 : !m <{is_static = false, is_weak = false}>
    simulation.class.field @arr of @C at 3 : !array <{is_static = false, is_weak = false}>
    simulation.class.field @st of @C at 4 : !struct <{is_static = false, is_weak = false}>
    simulation.class.field @u of @C at 5 : !union <{is_static = false, is_weak = false}>
    simulation.func @top(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %h = simulation.class.null : !h
      simulation.class.direct_call @read %h() {simulation.reads_sampled_values} : (!h) -> ()
      simulation.return
    }
    simulation.func @read(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                          %h: !h {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.class.field_ref %h[@q] : !h -> !simulation.managed_ref<!q, @C>
      %a = simulation.class.field_ref %h[@a] : !h -> !simulation.managed_ref<!a, @C>
      %m = simulation.class.field_ref %h[@m] : !h -> !simulation.managed_ref<!m, @C>
      %arr = simulation.class.field_ref %h[@arr] : !h -> !simulation.managed_ref<!array, @C>
      %st = simulation.class.field_ref %h[@st] : !h -> !simulation.managed_ref<!struct, @C>
      %u = simulation.class.field_ref %h[@u] : !h -> !simulation.managed_ref<!union, @C>
      %v = simulation.managed.load %q : !simulation.managed_ref<!q, @C> -> !q
      %w = simulation.managed.load %a : !simulation.managed_ref<!a, @C> -> !a
      %x = simulation.managed.load %m : !simulation.managed_ref<!m, @C> -> !m
      %y = simulation.managed.load %arr : !simulation.managed_ref<!array, @C> -> !array
      %z = simulation.managed.load %st : !simulation.managed_ref<!struct, @C> -> !struct
      %r = simulation.argument_ref.from_managed %u : !simulation.managed_ref<!union, @C> -> !simulation.argument_ref<!union>
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @read.$sampled(
    // CHECK-COUNT-6: simulation.class.sampled
    // CHECK: simulation.argument_ref.from_ref
  }
}
