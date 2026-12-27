// RUN: talos-opt %s --finalize-native-functions | FileCheck %s

// Pending marks must cover each write at the next observation (4.6).
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<65536xi8>) : !llvm.array<65536 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<517xi8>) : !llvm.array<517 x i8>
  llvm.func @observe()

  // The index is local to the loop, but the three blocks and their
  // two parents are fixed. The loop may exit without writing (4.6).
  // CHECK-LABEL: llvm.func @fixed(
  // CHECK-NOT: llvm.br
  // CHECK: %[[MAP:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.getelementptr %[[MAP]][128]
  // CHECK: llvm.mlir.constant(3 : i64)
  // CHECK-NEXT: "llvm.intr.memset"
  // CHECK: llvm.getelementptr %[[MAP]][513]
  // CHECK: llvm.mlir.constant(2 : i64)
  // CHECK-NEXT: "llvm.intr.memset"
  // CHECK-NEXT: llvm.br
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.return
  llvm.func @fixed(%limit: i64, %v: i8) {
    %zero = llvm.mlir.constant(0 : i64) : i64
    %one = llvm.mlir.constant(1 : i64) : i64
    llvm.br ^loop(%zero : i64)
  ^loop(%i: i64):
    %more = llvm.icmp "ult" %i, %limit : i64
    llvm.cond_br %more, ^body, ^done
  ^body:
    %mask = llvm.mlir.constant(255 : i64) : i64
    %at = llvm.and %i, %mask : i64
    schedule.state.store %v, @__talos_state_value[%at + 16383] <{alignment = 1 : i64, window = array<i64: 16383, 16639>}> : i8
    %next = llvm.add %i, %one : i64
    llvm.br ^loop(%next : i64)
  ^done:
    llvm.return
  }

  // [127,512) reaches four blocks, including the first partial block.
  // [127,513) reaches five. The observer can consume the first mark.
  // CHECK-LABEL: llvm.func @boundary(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.br
  // CHECK: %[[M:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.getelementptr %[[M]][1]
  // CHECK: llvm.mlir.constant(4 : i64)
  // CHECK-NEXT: "llvm.intr.memset"
  // CHECK: llvm.getelementptr %[[M]][513]
  // CHECK-NEXT: llvm.store
  // CHECK: llvm.store %{{.*}}, %[[DST:[a-zA-Z0-9_]+]]
  // CHECK: llvm.call @observe
  // CHECK: %[[ALL:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK-NEXT: %[[ONE:.*]] = llvm.mlir.constant(1 : i8)
  // CHECK-NEXT: llvm.store %[[ONE]], %[[ALL]]
  // CHECK: llvm.store %{{.*}}, %[[DST]]
  // CHECK: llvm.cond_br
  llvm.func @boundary(%at: i64, %v: i8, %more: i1) {
    llvm.br ^loop
  ^loop:
    schedule.state.store %v, @__talos_state_value[%at + 127] <{alignment = 1 : i64, window = array<i64: 127, 512>}> : i8
    llvm.call @observe() : () -> ()
    schedule.state.store %v, @__talos_state_value[%at + 127] <{alignment = 1 : i64, window = array<i64: 127, 513>, written_bits = array<i64: 1016, 8>}> : i8
    llvm.cond_br %more, ^loop, ^done
  ^done:
    llvm.return
  }

  // An observation on just one path suffices to consume the flag.
  // CHECK-LABEL: llvm.func @sometimes(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.call @observe
  // CHECK-NEXT: llvm.br
  // CHECK: %[[AFTER:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.store %{{.*}}, %[[AFTER]]
  // CHECK: llvm.mlir.addressof @__talos_state_value
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.return
  llvm.func @sometimes(%i: i64, %v: i8, %call: i1, %more: i1) {
    llvm.br ^loop
  ^loop:
    llvm.cond_br %call, ^observe, ^body
  ^observe:
    llvm.call @observe() : () -> ()
    llvm.br ^body
  ^body:
    schedule.state.store %v, @__talos_state_value[%i] <{alignment = 1 : i64, window = array<i64: 0, 4096>}> : i8
    llvm.cond_br %more, ^loop, ^done
  ^done:
    llvm.return
  }

  // Written bits alone do not constrain the physical window.
  // CHECK-LABEL: llvm.func @unbounded(
  // CHECK: %[[WHOLE:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.store %{{.*}}, %[[WHOLE]]
  // CHECK-NEXT: llvm.br
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.mlir.addressof @__talos_state_value
  // CHECK: llvm.cond_br
  llvm.func @unbounded(%at: i64, %v: i8, %more: i1) {
    llvm.br ^loop
  ^loop:
    schedule.state.store %v, @__talos_state_value[%at] <{alignment = 1 : i64, written_bits = array<i64: 0, 8>}> : i8
    llvm.cond_br %more, ^loop, ^done
  ^done:
    llvm.return
  }

  // A resumption can follow an import even without a call in the CFG.
  // CHECK-LABEL: llvm.func @suspend(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.intr.coro.suspend
  // CHECK: %[[RESUMED:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.store %{{.*}}, %[[RESUMED]]
  // CHECK: llvm.mlir.addressof @__talos_state_value
  llvm.func @suspend(%h: !llvm.ptr, %at: i64, %last: i1, %more: i1) {
    llvm.br ^loop
  ^loop:
    %save = llvm.intr.coro.save %h : (!llvm.ptr) -> token
    %status = llvm.intr.coro.suspend %save, %last : i8
    schedule.state.store %status, @__talos_state_value[%at] <{alignment = 1 : i64}> : i8
    llvm.cond_br %more, ^loop, ^done
  ^done:
    llvm.return
  }

  // An ordered NBA dispatch can select a different root each time (4.9.4).
  // CHECK-LABEL: llvm.func @dispatch(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.switch
  // CHECK: %[[SITE:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.store %{{.*}}, %[[SITE]]
  // CHECK: llvm.mlir.addressof @__talos_state_value
  llvm.func @dispatch(%sel: i32, %at: i64, %v: i8) {
    llvm.br ^loop
  ^loop:
    llvm.switch %sel : i32, ^done [0: ^body] {native.state_bases_per_iteration}
  ^body:
    schedule.state.store %v, @__talos_state_value[%at] <{alignment = 1 : i64}> : i8
    llvm.br ^loop
  ^done:
    llvm.return
  }

  // Two writes of the same blocks share the marks at the entry.
  // CHECK-LABEL: llvm.func @shared(
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: "llvm.intr.memset"
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.br
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.return
  llvm.func @shared(%i: i64, %v: i8, %first: i1, %more: i1) {
    llvm.br ^loop
  ^loop:
    llvm.cond_br %first, ^a, ^b
  ^a:
    schedule.state.store %v, @__talos_state_value[%i] <{alignment = 1 : i64, window = array<i64: 0, 512>}> : i8
    llvm.br ^latch
  ^b:
    schedule.state.store %v, @__talos_state_value[%i] <{alignment = 1 : i64, window = array<i64: 0, 512>}> : i8
    llvm.br ^latch
  ^latch:
    llvm.cond_br %more, ^loop, ^done
  ^done:
    llvm.return
  }

  // A loop that selects one of 20 blocks marks only what it writes.
  // CHECK-LABEL: llvm.func @selected(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.switch
  // CHECK-COUNT-5: "llvm.intr.memset"
  // CHECK: llvm.return
  llvm.func @selected(%sel: i32, %i: i64, %v: i8, %more: i1) {
    llvm.br ^loop
  ^loop:
    llvm.switch %sel : i32, ^e [0: ^a, 1: ^b, 2: ^c, 3: ^d]
  ^a:
    schedule.state.store %v, @__talos_state_value[%i] <{alignment = 1 : i64, window = array<i64: 0, 512>}> : i8
    llvm.br ^latch
  ^b:
    schedule.state.store %v, @__talos_state_value[%i + 1024] <{alignment = 1 : i64, window = array<i64: 1024, 1536>}> : i8
    llvm.br ^latch
  ^c:
    schedule.state.store %v, @__talos_state_value[%i + 2048] <{alignment = 1 : i64, window = array<i64: 2048, 2560>}> : i8
    llvm.br ^latch
  ^d:
    schedule.state.store %v, @__talos_state_value[%i + 3072] <{alignment = 1 : i64, window = array<i64: 3072, 3584>}> : i8
    llvm.br ^latch
  ^e:
    schedule.state.store %v, @__talos_state_value[%i + 4096] <{alignment = 1 : i64, window = array<i64: 4096, 4608>}> : i8
    llvm.br ^latch
  ^latch:
    llvm.cond_br %more, ^loop, ^done
  ^done:
    llvm.return
  }
}
