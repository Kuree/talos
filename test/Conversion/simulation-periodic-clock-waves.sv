// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval sim-opt-level=3 timing=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s < %t.trace
// RUN: FileCheck %s --check-prefix=PLAN < %t.mlir

// The generated calendar owns each signal that a process, after any start,
// only alternates with one high and one low time (IEEE 1800-2023 9.4.1,
// 9.4.5), also where the two differ. `h` has three times and `i` stops, so
// they stay with their processes.
// CHECK: talos periodic signal proof: clocks=7 copies=0
// PLAN: llvm.mlir.global internal constant @__talos_periodic_clock_plan_v2() {{.*}} : !llvm.array<7 x
module top #(parameter HALF = 8);
  logic a = 0, b = 0, c = 0, d = 0, e = 0, f = 1, g = 0, h = 0, i = 0, reset;
  always a = #5 ~a;
  initial forever begin #3 b = 1; #7 b = 0; end
  initial begin repeat (4) #5 c = ~c; forever #6 c = !c; end
  initial begin
    reset = 1;
    #20 reset = 0;
    forever begin d = 1; #1 d = 0; #2; end
  end
  initial begin #2; while (1) begin e = 1; #4 e = 0; #1; end end
  always #HALF f = !f;
  initial begin
    automatic bit level = 0;
    forever begin #9 level = !level; g = level; end
  end
  initial forever begin #1 h = 1; #2 h = 0; #3 h = 1; #4 h = 0; end
  initial repeat (9) #5 i = ~i;
  int n;
  always @(posedge a or posedge b or posedge c or posedge d or posedge e or
           posedge f or posedge g or posedge h or posedge i) n++;
  initial begin #130 $display("%0d %b", n, reset); $finish; end
endmodule
