// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' -o %t.talos.mlir
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=0' -o %t.sim.mlir
// RUN: FileCheck %s --check-prefix=SIM < %t.sim.mlir
// RUN: talos-opt %t.sim.mlir '--encode-talos-sim-to-bytecode=vpi=off' --convert-talos-sim-processes-to-llvm-coroutines | talos-translate --mlir-to-llvmir | %llvm_dist/bin/opt -passes='coro-early,coro-split<reuse-storage>,coro-cleanup' | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s

// IEEE 1800-2023 13.5.2: changes made through a ref formal are visible to the
// caller at once. A function returns without suspending (13.4), the processes
// it spawns cannot use the formal (9.3.2), and only static variables can be
// referenced hierarchically (6.21, 13.4.2), so a private automatic passed to
// a function's ref formal is passed by value to a clone that returns the
// final value. The same variable passed to two ref formals, and a variable
// passed to a formal of another equivalent type (6.22.2 c), keep their
// references.

// One clone per function; only the aliased and the retyped calls still pass
// references.
// SIM-NOT: simulation.argument_ref.from_ref
// SIM: simulation.func private @{{[^(]+}}.__talos_copy_in_out_0(
// SIM-NOT: simulation.argument_ref.from_ref
// SIM: simulation.func private @{{[^(]+}}.__talos_copy_in_out_0(
// SIM-NOT: simulation.argument_ref.from_ref
// SIM: simulation.func private @{{[^(]+}}.__talos_copy_in_out_0(
// SIM-NOT: simulation.argument_ref.from_ref
// SIM: simulation.func private @{{[^(]+}}.__talos_copy_in_out_0(
// SIM-NOT: simulation.argument_ref.from_ref
// SIM: simulation.func private @{{[^(]+}}.__talos_copy_in_out_0(
// SIM-NOT: simulation.argument_ref.from_ref
// SIM: simulation.call @{{[^(]+}}.__talos_copy_in_out_0({{.*}}) -> !simulation.queue
// SIM-NOT: simulation.argument_ref.from_ref
// SIM: %[[ALIAS:.+]] = simulation.argument_ref.from_ref
// SIM-NEXT: simulation.call @{{[^(]+}}(%{{[^,]+}}, %[[ALIAS]], %[[ALIAS]])
// SIM-NOT: simulation.argument_ref.from_ref
// SIM: simulation.argument_ref.from_ref %{{.+}} : !simulation.ref<!simulation.packed_struct<{{.+}}>> -> !simulation.argument_ref<i32>
// SIM-NOT: simulation.argument_ref.from_ref

// CHECK: collected 3 sum 60
// CHECK: counter 3
// CHECK: peek 5 limit 5
// CHECK: early 7
// CHECK: nested 2
// CHECK: doubled 6
// CHECK: aliased 11
// CHECK: pair 1 3

class Item;
  int v;
  function new(int v);
    this.v = v;
  endfunction
endclass

class Registry;
  static Item items[$];

  static function void add(int v);
    Item item = new(v);
    items.push_back(item);
  endfunction

  // Appends to the caller's queue, which starts empty.
  static function void get_all(ref Item all[$]);
    foreach (items[i])
      all.push_back(items[i]);
  endfunction
endclass

module top;
  // A read-modify-write through the formal.
  function automatic void bump(ref int count, input int by);
    count = count + by;
  endfunction

  // A const ref is only read.
  function automatic int peek(const ref int limit);
    return limit;
  endfunction

  // The final value is copied back on every return.
  function automatic void stop_at(ref int value, input int limit);
    for (int i = 0; i < 100; i++) begin
      if (value == limit)
        return;
      value = value + 1;
    end
  endfunction

  // The function passes its own local by reference again.
  function automatic int count_items();
    Item local_items[$];
    Registry::get_all(local_items);
    return local_items.size() - 1;
  endfunction

  // A function taking a reference passes its own local by reference.
  function automatic void collect_twice(ref Item all[$]);
    Item more[$];
    Registry::get_all(more);
    foreach (more[i]) begin
      all.push_back(more[i]);
      all.push_back(more[i]);
    end
  endfunction

  // Both formals name one variable: every write is seen through the other.
  function automatic void both(ref int x, ref int y);
    x = x + 1;
    y = y + 10;
  endfunction

  // The formal views a packed structure as an equivalent integral type.
  typedef struct packed { bit [15:0] hi, lo; } pair_t;
  function automatic void increment(ref int unsigned word);
    word = word + 1;
  endfunction

  initial begin
    automatic Item collected[$];
    automatic int sum;
    automatic int counter;
    automatic int limit;
    automatic int value;
    automatic int shared;
    automatic Item doubled[$];
    automatic pair_t pair;
    Registry::add(10);
    Registry::add(20);
    Registry::add(30);
    Registry::get_all(collected);
    foreach (collected[i])
      sum += collected[i].v;
    $display("collected %0d sum %0d", collected.size(), sum);
    bump(counter, 1);
    bump(counter, 2);
    $display("counter %0d", counter);
    limit = 5;
    $display("peek %0d limit %0d", peek(limit), limit);
    value = 3;
    stop_at(value, 7);
    $display("early %0d", value);
    $display("nested %0d", count_items());
    collect_twice(doubled);
    $display("doubled %0d", doubled.size());
    shared = 0;
    both(shared, shared);
    $display("aliased %0d", shared);
    pair = '{hi: 1, lo: 2};
    increment(pair);
    $display("pair %0d %0d", pair.hi, pair.lo);
  end
endmodule
