// RUN: talos-opt %s --finalize-native-functions | FileCheck %s

// Both state planes share the marks consumed at reentry (IEEE 1800-2023 4.6).
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<16384xi8>) : !llvm.array<16384 x i8>
  llvm.mlir.global internal @__talos_state_unknown(dense<0> : tensor<16384xi8>) : !llvm.array<16384 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<129xi8>) : !llvm.array<129 x i8>
  llvm.func @observe()
  // Both destinations use one whole-import flag before the outer loop.
  // CHECK-LABEL: llvm.func @nested(
  // CHECK: %[[MAP:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK-NEXT: %[[ONE:.*]] = llvm.mlir.constant(1 : i8)
  // CHECK-NEXT: llvm.store %[[ONE]], %[[MAP]]
  // CHECK-NEXT: llvm.br
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.cond_br
  // CHECK: llvm.cond_br
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.mlir.addressof @__talos_state_value
  // CHECK: llvm.mlir.addressof @__talos_state_unknown
  // CHECK-NOT: llvm.cond_br
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.return
  llvm.func @nested(%v: i8, %x: i8) {
    %zero = llvm.mlir.constant(0 : i64) : i64
    %one = llvm.mlir.constant(1 : i64) : i64
    %side = llvm.mlir.constant(64 : i64) : i64
    llvm.br ^row(%zero : i64)
  ^row(%i: i64):
    %more = llvm.icmp "ult" %i, %side : i64
    llvm.cond_br %more, ^col(%zero : i64), ^done
  ^col(%j: i64):
    %test = llvm.icmp "ult" %j, %side : i64
    llvm.cond_br %test, ^body, ^next
  ^body:
    %base = llvm.mul %i, %side : i64
    %at = llvm.add %base, %j : i64
    schedule.state.store %v, @__talos_state_value[%at + 1] <{alignment = 1 : i64, window = array<i64: 1, 4097>}> : i8
    schedule.state.store %x, @__talos_state_unknown[%at + 1] <{alignment = 1 : i64, window = array<i64: 1, 4097>}> : i8
    %inc = llvm.add %j, %one : i64
    llvm.br ^col(%inc : i64)
  ^next:
    %ii = llvm.add %i, %one : i64
    llvm.br ^row(%ii : i64)
  ^done:
    llvm.return
  }

  // The first loop branches directly to the second. Leave its conditional
  // edge intact. The dynamic store after the loop gets an exact mark.
  // CHECK-LABEL: llvm.func @chain(
  // CHECK: llvm.cond_br {{.*}}, ^[[SECOND:bb[0-9]+]]({{.*}} : i64)
  // CHECK-NEXT: ^[[SECOND]](%[[I:[a-zA-Z0-9_]+]]: i64):
  // CHECK: llvm.cond_br
  // CHECK: %[[FLAG:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.store %{{.*}}, %[[FLAG]]
  // CHECK: llvm.br ^[[SECOND]](
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.add %[[I]],
  // CHECK: llvm.lshr
  // CHECK: llvm.store
  // CHECK: llvm.return
  llvm.func @chain(%v: i8, %start: i64) {
    %zero = llvm.mlir.constant(0 : i64) : i64
    %one = llvm.mlir.constant(1 : i64) : i64
    %limit = llvm.mlir.constant(1024 : i64) : i64
    llvm.br ^first(%start : i64)
  ^first(%n: i64):
    %less = llvm.icmp "ult" %n, %limit : i64
    %inc = llvm.add %n, %one : i64
    llvm.cond_br %less, ^first(%inc : i64), ^second(%zero : i64)
  ^second(%i: i64):
    %more = llvm.icmp "ult" %i, %limit : i64
    llvm.cond_br %more, ^body, ^done
  ^body:
    schedule.state.store %v, @__talos_state_value[%i] <{alignment = 1 : i64, window = array<i64: 0, 1024>}> : i8
    %next = llvm.add %i, %one : i64
    llvm.br ^second(%next : i64)
  ^done:
    schedule.state.store %v, @__talos_state_value[%i] <{alignment = 1 : i64}> : i8
    llvm.return
  }

  // The destination is defined outside the cycle. The copy touches two
  // blocks and must mark both after every possible observation.
  // CHECK-LABEL: llvm.func @bulk(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.call @observe
  // CHECK: llvm.cond_br
  // CHECK: %[[M:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.getelementptr %[[M]][1]
  // CHECK: llvm.mlir.constant(2 : i64)
  // CHECK-NEXT: "llvm.intr.memset"
  // CHECK-NEXT: "llvm.intr.memcpy"
  // CHECK-NEXT: llvm.cond_br
  // CHECK-NOT: "llvm.intr.memcpy"
  // CHECK: llvm.return
  llvm.func @bulk(%src: !llvm.ptr, %again: i1, %stop: i1) {
    %size = llvm.mlir.constant(32 : i64) : i64
    %dst = schedule.state.window_address @__talos_state_value[%size + 88] : !llvm.ptr
    llvm.br ^outer
  ^outer:
    llvm.call @observe() : () -> ()
    llvm.br ^inner
  ^inner:
    llvm.cond_br %stop, ^done, ^copy
  ^copy:
    "llvm.intr.memcpy"(%dst, %src, %size) <{isVolatile = false}> : (!llvm.ptr, !llvm.ptr, i64) -> ()
    llvm.cond_br %again, ^inner, ^outer
  ^done:
    llvm.return
  }

  // An observer may consume both planes' marks on every iteration.
  // CHECK-LABEL: llvm.func @reenter(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.br
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.call @observe
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.cond_br
  llvm.func @reenter(%v: i8, %more: i1) {
    llvm.br ^loop
  ^loop:
    schedule.state.store %v, @__talos_state_value[0] <{alignment = 1 : i64}> : i8
    llvm.call @observe() : () -> ()
    schedule.state.store %v, @__talos_state_unknown[0] <{alignment = 1 : i64}> : i8
    llvm.cond_br %more, ^loop, ^done
  ^done:
    llvm.return
  }
}
