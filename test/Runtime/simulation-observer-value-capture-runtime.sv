// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' -o %t.talos.mlir
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=0' -o %t.sim.mlir
// RUN: FileCheck %s --check-prefix=SIM < %t.sim.mlir
// RUN: talos-opt %t.sim.mlir '--encode-talos-sim-to-bytecode=vpi=off' --convert-talos-sim-processes-to-llvm-coroutines | talos-translate --mlir-to-llvmir | %llvm_dist/bin/opt -passes='coro-early,coro-split<reuse-storage>,coro-cleanup' | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s

// IEEE 1800-2023 9.4.3: a wait blocks until its condition becomes true.
// Automatic task items cannot be accessed by hierarchical references
// (13.3.1), so a wait whose condition reads automatics that only its own
// suspended process writes takes their values when it begins (observer
// value captures). A local a forked child may write keeps its reference.

// Storage, the automatic's value, and the storage dependency; the shared
// local stays a reference capture and a dependency.
// SIM-DAG: : !simulation.ref<i1>, i1, !simulation.ref<i1>) captures 2
// SIM-DAG: : !simulation.ref<i8>, i8, !simulation.ref<i8>) captures 2
// SIM-DAG: : !simulation.ref<i64>, i64, !simulation.ref<i64>) captures 2
// SIM-DAG: : !simulation.ref<i32>, i32, !simulation.ref<i32>) captures 2
// SIM-DAG: : !simulation.ref<i32>, !simulation.ref<i32>, !simulation.ref<i32>, !simulation.ref<i32>) captures 2
// SIM-DAG: : !simulation.ref<i8>, i8, !simulation.ref<i8>) captures 2
// A condition on automatics alone keeps no dependency.
// SIM-DAG: values(%{{[^:]+}} : i32) captures 1
// SIM-DAG: values(%{{[^:]+}} : i32) captures 1

// CHECK: ready 3 at 0
// CHECK: flag 1 at 1
// CHECK: level 10 at 2
// CHECK: level 11 at 3
// CHECK: level 12 at 4
// CHECK: stamp 8000000000000005 at 5
// CHECK: count 3 at 25
// CHECK: shared 7 at 36
// CHECK: below -4 at 47
// CHECK-NOT: never

module top;
  bit clk;
  bit flag;
  byte level;
  byte depth;
  longint stamp;
  // Initialized before any procedure starts (6.8), but not a constant.
  int ready_base = 3;
  int count;
  int shared_count;

  // One bit.
  task automatic wait_flag(bit want);
    bit expected;
    expected = want;
    wait (flag == expected);
    $display("flag %0d at %0t", flag, $time);
  endtask

  // Each iteration binds a new value.
  task automatic wait_level(byte base);
    byte target;
    for (int i = 0; i < 3; i++) begin
      target = base + byte'(i);
      wait (level == target);
      $display("level %0d at %0t", level, $time);
    end
  endtask

  // All 64 bits, top bit set.
  task automatic wait_stamp(longint delta);
    longint goal;
    goal = 64'h8000_0000_0000_0000 + delta;
    wait (stamp == goal);
    $display("stamp %h at %0t", stamp, $time);
  endtask

  // A signed value with its top bit set: the comparison stays signed.
  task automatic wait_below(byte limit);
    byte floor;
    floor = limit;
    wait (depth < floor);
    $display("below %0d at %0t", depth, $time);
  endtask

  // Nothing but the process itself can change these conditions: the first
  // holds when the wait begins, the second never does.
  task automatic wait_ready();
    int k;
    k = ready_base;
    wait (k == 3);
    $display("ready %0d at %0t", k, $time);
  endtask

  task automatic wait_never();
    int k;
    k = ready_base;
    wait (k == 4);
    $display("never %0d at %0t", k, $time);
  endtask

  // An iff qualifier (9.4.2) reading an automatic.
  task automatic wait_count(int n);
    int goal;
    goal = n;
    @(posedge clk iff (count == goal));
    $display("count %0d at %0t", count, $time);
  endtask

  // The child writes goal while the parent waits: the wait must see it.
  task automatic wait_shared();
    int goal;
    goal = 5;
    fork
      #20 goal = 7;
    join_none
    wait (shared_count == goal);
    $display("shared %0d at %0t", shared_count, $time);
  endtask

  always #5 clk = !clk;

  initial begin
    fork
      wait_flag(1);
      wait_level(10);
      wait_stamp(5);
      wait_count(3);
      wait_shared();
      wait_below(-3);
      wait_ready();
      wait_never();
    join_none
    #1 flag = 1;
    #1 level = 10;
    #1 level = 11;
    #1 level = 12;
    #1 stamp = 64'h8000_0000_0000_0005;
    #1 count = 1;
    #10 count = 3;
    #10 shared_count = 5;
    #10 shared_count = 7;
    #10 depth = -2;
    #1 depth = -4;
    #10 $finish;
  end
endmodule
