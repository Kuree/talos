// RUN: %talos --std=1800-2023 -emit-talos %s -o %t.talos.mlir
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=0 vpi=read' -o %t.lowered.mlir
// RUN: FileCheck %s --check-prefix=INPUT < %t.lowered.mlir
// RUN: talos-opt %t.lowered.mlir --canonicalize --cse | FileCheck %s --check-prefix=INPUT
// RUN: talos-opt %t.lowered.mlir --canonicalize --cse | FileCheck %s --check-prefix=SHARED
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=0' '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' -o %t.off.mlir
// RUN: FileCheck %s --check-prefix=OFF < %t.off.mlir
// RUN: talos-opt %t.off.mlir --encode-talos-sim-to-bytecode='vpi=off' --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | talos-translate --mlir-to-llvmir | opt -S -passes=verify -o /dev/null

// IEEE 19.3 and 19.8.1: an input is a variable holding a copied value. Allocate
// only when its address is used, at a point dominating conditional uses. Two
// distinct formals require independent copies even for the same SSA constant.
// Subsequent value reads load the copy after a writable helper call. Inputs
// used solely as values, including the constructor payload, stay in SSA.
// Without VPI these private copies then go to the helpers by value (13.5.2,
// talos-sim-copy-ref-arguments), so the checks lower with VPI reads, which
// keep the references.

// INPUT: %[[CTOR_COPY:[^ ]+]] = simulation.ref.alloc {{.*}} : i32 -> !simulation.ref<i32>
// INPUT: %[[CTOR_REF:[^ ]+]] = simulation.argument_ref.from_ref %[[CTOR_COPY]]
// INPUT: simulation.call @[[READ:unit_[0-9]+]](%{{.*}}, %[[CTOR_REF]])
// INPUT-NOT: simulation.ref.alloc
// INPUT: simulation.call @[[READ]](%{{.*}}, %[[CTOR_REF]])
// INPUT-NOT: simulation.ref.alloc
// INPUT: simulation.covergroup.create {{.*}} argument_count 2 {{.*}} : (i32, i32, i32, i32, i32)
// INPUT: %[[FROZEN:[^ ]+]] = simulation.covergroup.formal_read {{.*}} -> i32
// INPUT: %[[SCALAR:[^ ]+]] = simulation.covergroup.formal_read {{.*}} -> i32
// INPUT: %[[SAMPLE_COPY:[^ ]+]] = simulation.ref.alloc %[[FROZEN]]
// INPUT: %[[SAMPLE_REF:[^ ]+]] = simulation.argument_ref.from_ref %[[SAMPLE_COPY]]
// INPUT: simulation.call @[[READ]](%{{.*}}, %[[SAMPLE_REF]])
// INPUT-NOT: simulation.ref.alloc %[[SCALAR]]
// INPUT: simulation.covergroup.create {{.*}} argument_count 0
// INPUT: %[[LEFT:[^ ]+]] = simulation.ref.alloc {{.*}} : i32 -> !simulation.ref<i32>
// INPUT: %[[RIGHT:[^ ]+]] = simulation.ref.alloc {{.*}} : i32 -> !simulation.ref<i32>
// INPUT: cf.cond_br
// INPUT: %[[LEFT_REF:[^ ]+]] = simulation.argument_ref.from_ref %[[LEFT]]
// INPUT: simulation.call {{.*}}(%{{.*}}, %[[LEFT_REF]])
// INPUT-NOT: simulation.ref.alloc
// INPUT: simulation.ref.load %[[LEFT]] : !simulation.ref<i32> -> i32
// INPUT: %[[CURRENT:[^ ]+]] = simulation.ref.load %[[LEFT]] : !simulation.ref<i32> -> i32
// INPUT: %[[RIGHT_REF:[^ ]+]] = simulation.argument_ref.from_ref %[[RIGHT]]
// INPUT: %[[OTHER:[^ ]+]] = simulation.call @[[READ]](%{{.*}}, %[[RIGHT_REF]])
// INPUT: arith.addi %[[CURRENT]], %[[OTHER]]

// Without VPI no reference is left: bump returns its result and the final
// value of left, which is 2, so the sum is read_int(right) + 2.
// OFF-NOT: simulation.argument_ref.from_ref
// OFF: %{{.+}}:2 = simulation.call @{{unit_[0-9]+}}.__talos_copy_in_out_0(%{{[^)]+}}) : (!simulation.context) -> (i32, i32)
// OFF-NOT: simulation.argument_ref.from_ref
// OFF: %[[OTHER:.+]] = simulation.call @{{unit_[0-9]+}}.__talos_copy_in_out_0(%{{[^,]+}}, %{{[^)]+}}) : (!simulation.context, i32) -> i32
// OFF: %[[LEFT:.+]] = arith.constant {{.*}} 2 : i32
// OFF-NEXT: arith.addi %[[OTHER]], %[[LEFT]] : i32
// OFF-NOT: simulation.argument_ref.from_ref

// SHARED: simulation.covergroup.create {{.*}} argument_count 0
// SHARED: simulation.ref.alloc %[[SAME:[^ ]+]] : i32 -> !simulation.ref<i32>
// SHARED: simulation.ref.alloc %[[SAME]] : i32 -> !simulation.ref<i32>

module top;
  bit choose = 1;
  function automatic int read_int(const ref int target);
    return target;
  endfunction
  function automatic int bump(ref int target);
    target++;
    return target;
  endfunction
  covergroup captured(input int frozen, input int scalar);
    option.at_least = read_int(frozen);
    cp: coverpoint read_int(frozen) { bins one = {read_int(frozen)}; }
    plain: coverpoint scalar { bins seven = {7}; }
  endgroup
  covergroup copied with function sample(input int left, input int right,
                                         input bit branch);
    cp: coverpoint branch ? (bump(left) ? left + read_int(right) : -1) : left {
      bins both = {1, 3};
    }
  endgroup
  captured frozen;
  copied local_copy;
  initial begin
    frozen = new(1, 7);
    frozen.sample();
    local_copy = new;
    local_copy.sample(1, 1, choose);
  end
endmodule
