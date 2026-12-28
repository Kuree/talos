// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines --split-input-file --verify-diagnostics

// RUN: talos-opt %s --finalize-native-functions --split-input-file --verify-diagnostics

// The runtime calls the checkpoint copy by address. It has a status
// return, but no current process to own a history ring (16.9.3).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @talos_rt_v1_sampled_history(!llvm.ptr, i64, i64, i64, i32, i32, !llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
  llvm.func @cold(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.checkpoint_only} {
    %n = llvm.mlir.constant(1 : i64) : i64
    %gate = llvm.mlir.constant(1 : i32) : i32
    %ptr = llvm.mlir.zero : !llvm.ptr
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_sampled_history}}
    %status = llvm.call @talos_rt_v1_sampled_history(%ctx, %n, %n, %n, %gate, %gate, %ptr, %ptr, %ptr, %ptr) : (!llvm.ptr, i64, i64, i64, i32, i32, !llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
    llvm.return %status : i32
  }
}

// -----

// A checkpoint also checks its callees. A call in a recursive helper
// must not acquire permission from its caller.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @talos_rt_v1_process_current(!llvm.ptr) -> i64
  llvm.func @cold(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.checkpoint_only} {
    %status = llvm.call @helper(%ctx) : (!llvm.ptr) -> i32
    llvm.return %status : i32
  }
  llvm.func @helper(%ctx: !llvm.ptr) -> i32 {
    %status = llvm.call @helper(%ctx) : (!llvm.ptr) -> i32
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_process_current}}
    %p = llvm.call @talos_rt_v1_process_current(%ctx) : (!llvm.ptr) -> i64
    llvm.return %status : i32
  }
}

// -----

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  // expected-error @+1 {{checkpoint callback body must have type i32 (ptr)}}
  llvm.func @cold(%ctx: !llvm.ptr) attributes {schedule.eval.checkpoint_only} {
    llvm.return
  }
}

// -----

// A direct output still needs a channel for a failed enqueue (16.4.1).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @talos_rt_v1_deferred_enqueue(!llvm.ptr, i64) -> i64
  llvm.func @hot(%ctx: !llvm.ptr) attributes {schedule.eval.call_closure_root} {
    %n = llvm.mlir.constant(1 : i64) : i64
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_deferred_enqueue}}
    %t = llvm.call @talos_rt_v1_deferred_enqueue(%ctx, %n) {schedule.eval.direct_output} : (!llvm.ptr, i64) -> i64
    llvm.return
  }
}

// -----

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @hot(%fn: !llvm.ptr) attributes {schedule.eval.call_closure_root} {
    // expected-error @+1 {{generated eval indirect call has no targets}}
    llvm.call %fn() {schedule.eval.allowed_callees = []} : !llvm.ptr, () -> ()
    llvm.return
  }
}

// -----

// A termination request can fail. A body with no status return cannot
// discard the result of the call (20.2).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @talos_rt_v1_scheduler_finish(!llvm.ptr, i32) -> i32
  llvm.func @hot(%ctx: !llvm.ptr) attributes {schedule.eval.call_closure_root} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_scheduler_finish}}
    %status = llvm.call @talos_rt_v1_scheduler_finish(%ctx, %zero) : (!llvm.ptr, i32) -> i32
    llvm.return
  }
}

// -----

// A function called in an activation returns its values and then the status,
// so $fatal and a deferred report in it can report a failure (20.10, 16.4.1).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @talos_rt_v1_scheduler_fatal(!llvm.ptr, i32) -> i32
  llvm.func @talos_rt_v1_deferred_enqueue(!llvm.ptr, i64) -> i64
  llvm.func @hot(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.call_closure_root} {
    %r = llvm.call @value(%ctx) : (!llvm.ptr) -> !llvm.struct<(i64, i32)>
    %status = llvm.extractvalue %r[1] : !llvm.struct<(i64, i32)>
    llvm.return %status : i32
  }
  llvm.func internal @value(%ctx: !llvm.ptr) -> !llvm.struct<(i64, i32)> {
    %one = llvm.mlir.constant(1 : i32) : i32
    %n = llvm.mlir.constant(1 : i64) : i64
    %t = llvm.call @talos_rt_v1_deferred_enqueue(%ctx, %n) {schedule.eval.direct_output} : (!llvm.ptr, i64) -> i64
    %status = llvm.call @talos_rt_v1_scheduler_fatal(%ctx, %one) : (!llvm.ptr, i32) -> i32
    %p = llvm.mlir.poison : !llvm.struct<(i64, i32)>
    %v = llvm.insertvalue %t, %p[0] : !llvm.struct<(i64, i32)>
    %r = llvm.insertvalue %status, %v[1] : !llvm.struct<(i64, i32)>
    llvm.return %r : !llvm.struct<(i64, i32)>
  }
}

// -----

// Values alone are no status, and an unused status is lost (20.2).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @talos_rt_v1_scheduler_finish(!llvm.ptr, i32) -> i32
  llvm.func @values(%ctx: !llvm.ptr) -> !llvm.struct<(i32, i64)> attributes {schedule.eval.call_closure_root} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_scheduler_finish}}
    %status = llvm.call @talos_rt_v1_scheduler_finish(%ctx, %zero) : (!llvm.ptr, i32) -> i32
    %p = llvm.mlir.zero : !llvm.struct<(i32, i64)>
    %r = llvm.insertvalue %status, %p[0] : !llvm.struct<(i32, i64)>
    llvm.return %r : !llvm.struct<(i32, i64)>
  }
  llvm.func @unused(%ctx: !llvm.ptr) -> !llvm.struct<(i64, i32)> attributes {schedule.eval.call_closure_root} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_scheduler_finish}}
    %status = llvm.call @talos_rt_v1_scheduler_finish(%ctx, %zero) : (!llvm.ptr, i32) -> i32
    %r = llvm.mlir.zero : !llvm.struct<(i64, i32)>
    llvm.return %r : !llvm.struct<(i64, i32)>
  }
}

// -----

// An address added to a local dispatch can invalidate its target list.
// The missed alternative must not escape the final call closure check.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @talos_rt_v1_process_current(!llvm.ptr) -> i64
  llvm.func @root(%ctx: !llvm.ptr, %take: i1) -> i64 attributes {schedule.eval.call_closure_root} {
    %a = llvm.mlir.addressof @good : !llvm.ptr
    %b = llvm.mlir.addressof @bad : !llvm.ptr
    %fn = llvm.select %take, %b, %a : i1, !llvm.ptr
    // expected-error @+1 {{generated eval indirect call target set does not cover its operand}}
    %r = llvm.call %fn(%ctx) {schedule.eval.allowed_callees = [@good]} : !llvm.ptr, (!llvm.ptr) -> i64
    llvm.return %r : i64
  }
  llvm.func internal @bad(%ctx: !llvm.ptr) -> i64 {
    %p = llvm.call @talos_rt_v1_process_current(%ctx) : (!llvm.ptr) -> i64
    llvm.return %p : i64
  }
  llvm.func internal @good(%ctx: !llvm.ptr) -> i64 {
    %n = llvm.mlir.constant(0 : i64) : i64
    llvm.return %n : i64
  }
}

// -----

// A checked return alone supplies no managed lane. A formatter needs the
// context passed to the checkpoint by the runtime (21.3.3).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.eval.generated
} {
  llvm.func @talos_rt_v1_string_output_fields(!llvm.ptr, !llvm.ptr, i64, !llvm.ptr, i64, !llvm.ptr) -> i32
  llvm.func @hot(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.call_closure_root} {
    %n = llvm.mlir.constant(0 : i64) : i64
    %p = llvm.mlir.zero : !llvm.ptr
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_string_output_fields}}
    %status = llvm.call @talos_rt_v1_string_output_fields(%ctx, %p, %n, %p, %n, %p) : (!llvm.ptr, !llvm.ptr, i64, !llvm.ptr, i64, !llvm.ptr) -> i32
    llvm.return %status : i32
  }
  llvm.func @cold(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.checkpoint_only} {
    %n = llvm.mlir.constant(0 : i64) : i64
    %p = llvm.mlir.zero : !llvm.ptr
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_string_output_fields}}
    %status = llvm.call @talos_rt_v1_string_output_fields(%p, %p, %n, %p, %n, %p) : (!llvm.ptr, !llvm.ptr, i64, !llvm.ptr, i64, !llvm.ptr) -> i32
    llvm.return %status : i32
  }
  llvm.func @ignored(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.checkpoint_only} {
    %n = llvm.mlir.constant(0 : i64) : i64
    %p = llvm.mlir.zero : !llvm.ptr
    %zero = llvm.mlir.constant(0 : i32) : i32
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_string_output_fields}}
    %status = llvm.call @talos_rt_v1_string_output_fields(%ctx, %p, %n, %p, %n, %p) : (!llvm.ptr, !llvm.ptr, i64, !llvm.ptr, i64, !llvm.ptr) -> i32
    llvm.store %status, %p : i32, !llvm.ptr
    llvm.return %zero : i32
  }
}
