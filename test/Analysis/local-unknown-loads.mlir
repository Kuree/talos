// RUN: talos-opt %s --split-input-file --test-talos-local-unknown -o /dev/null 2>&1 | FileCheck %s

// An operation that takes its result from elsewhere may produce X/Z although
// none of its operands holds one: the value of a reference formal, a field of
// an object, an element of an array or a queue, a nonexistent entry (IEEE
// 1800-2023 7.4.5, 7.8.6), a sampled value, a net driver, a parsed string or
// an output of an imported subroutine. A store of such a value keeps both
// planes, and a later read of the variable is not free of X/Z in the copy. A
// value moved from a tested variable is.

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @formal {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @formal(%ctx: !c {simulation.capture_kind = 0 : i32},
        %from: !simulation.argument_ref<!l8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %v = simulation.argument_ref.load %from : !simulation.argument_ref<!l8> -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @formal benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @field {
    simulation.scope.decl 0
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @C_p of @C at 0 : !l8 <{is_static = false, is_weak = false}>
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @field(%ctx: !c {simulation.capture_kind = 0 : i32},
        %from: !simulation.class_handle<@C> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %f = simulation.class.field_ref %from[@C_p] : !simulation.class_handle<@C> -> !simulation.managed_ref<!l8, @C>
      %v = simulation.managed.load %f : !simulation.managed_ref<!l8, @C> -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @field benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @element {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @element(%ctx: !c {simulation.capture_kind = 0 : i32},
        %from: !simulation.dynamic_array<!l8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %zero = arith.constant 0 : i64
      %v = simulation.container.read %from, %zero : (!simulation.dynamic_array<!l8>, i64) -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @element benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @parsed {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @parsed(%ctx: !c {simulation.capture_kind = 0 : i32},
        %from: !simulation.string {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %v = simulation.string.parse_logic %from radix = <hex> : !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @parsed benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @popped {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @popped(%ctx: !c {simulation.capture_kind = 0 : i32},
        %from: !simulation.queue<!l8, 0> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %zero = arith.constant 0 : i64
      %v = simulation.queue.pop %from[%zero] : !simulation.queue<!l8, 0> -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @popped benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @entry {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @entry(%ctx: !c {simulation.capture_kind = 0 : i32},
        %from: !simulation.assoc_array<i32, !l8, true, false> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %key = arith.constant 7 : i32
      %v = simulation.assoc.read %from, %key : (!simulation.assoc_array<i32, !l8, true, false>, i32) -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @entry benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @plusarg {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @plusarg(%ctx: !c {simulation.capture_kind = 0 : i32},
        %from: !simulation.string {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %v = simulation.plusarg.parse_logic %from <{radix = #simulation.radix<hex>}> : (!simulation.string) -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @plusarg benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @sampled {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @sampled(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %from = simulation.context.storage %ctx[1] : !r8
      %v = simulation.assert.sampled_read %ctx from %from : (!c, !r8) -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @sampled benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @driver {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !l8 design
    simulation.driver.decl 0 in 0 drives 0 : !l8 design
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @driver(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %from = simulation.context.driver %ctx[0] : !simulation.driver<!l8>
      %v = simulation.driver.read %from : !simulation.driver<!l8> -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @driver benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @import {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @import(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %zero = simulation.logic.constant 0 : i8, 0 : i8 : !l8
      %v, %status = simulation.dpi.call "c_get" id 1 scope 0 context %ctx : !c(%zero) <{
          abi_signature = [#dpi.abi<kind = logic_vector, direction = output, width = 8, fourState = true, isSigned = false>,
                           #dpi.abi<kind = logic_vector, direction = output, width = 8, fourState = true, isSigned = false>],
          is_context = false, is_pure = false, is_task = false,
          source_column = 1 : i32, source_file = "t.sv", source_line = 1 : i32}> : (!l8) -> (!l8, !runtime.status)
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @import benefit
// CHECK-NEXT: read stored: written

// -----

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module {
  simulation.design @moved {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func @moved(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r8
      %out = simulation.context.storage %ctx[2] : !r8
      %from = simulation.context.storage %ctx[1] : !r8
      %v = simulation.ref.load %from {test.read = "source"} : !r8 -> !l8
      simulation.ref.store %v to %s {test.store = "value"} : !l8, !r8
      %again = simulation.ref.load %s {test.read = "stored"} : !r8 -> !l8
      %twice = simulation.logic.binary add %again, %again : !l8
      simulation.ref.store %twice to %out : !l8, !r8
      simulation.return
    }
  }
}

// CHECK-LABEL: local-unknown @moved benefit
// CHECK-NEXT: read source: gated
// CHECK-NEXT: read stored: gated
// CHECK-NEXT: store value: known
