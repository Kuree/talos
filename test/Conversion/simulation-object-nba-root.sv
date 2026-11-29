// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto sim-opt-level=3' | FileCheck %s

// IEEE 1800-2023 4.9.4, 10.4.2: an NBA evaluates its right-hand side when it
// runs and updates the target in the NBA region, and the collector may run in
// between. A queue, an associative array or a class handle (7.10, 7.8, 8.29)
// staged by an NBA goes to the runtime queue as an object, which the queued
// record keeps as a root until its commit; it is never staged as raw bits.
module object_nba_root;
  class C;
    int x;
    function new(int y);
      x = y;
    endfunction
  endclass
  logic clk = 0;
  int cycles = 0;
  int q[$];
  int a[int];
  C c;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    q <= {q, cycles};
    a <= a;
    c <= new(cycles);
    cycles <= cycles + 1;
    if (cycles == 4) $finish;
  end
endmodule

// CHECK-COUNT-3: llvm.call @talos_rt_v1_scheduler_object_nba({{.*}}) : (!llvm.ptr, !llvm.ptr, i64, i64, i64, !llvm.ptr, i64) -> i32
