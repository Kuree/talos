// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval sim-opt-level=3 timing=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s < %t.trace
// RUN: FileCheck %s --check-prefix=PLAN < %t.mlir

// Initialization belongs to the first activation. Only the repeating
// part drives the calendar (lrm-2023.txt:14011-14015, 14732-14736).
// The copy of a has its own time-zero evaluation (3895-3901) and can
// also see the first blocking assignment. Keep its original process.
// CHECK: talos periodic signal proof: clocks=4 copies=1 cadence-outputs=0 periodic-bits=4
// CHECK: talos periodic forwarding: aliases=0
// PLAN: llvm.mlir.global internal constant @__talos_periodic_clock_plan_v1() {{.*}} : !llvm.array<4 x
module top;
  logic a = 0, b, c, d;
  initial begin a = 1; forever #5 a = ~a; end
  initial begin #100 b = 1; forever #6 b = !b; end
  initial begin c = 0; forever begin #7 c = 1; #7 c = 0; end end
  always begin d = 1; #8; d = 0; #8; end
  wire copy = a;
  always @(copy) if ($time) $display("%b", copy);
  int n, falls;
  always @(negedge copy) falls++;
  always @(posedge a or posedge b or posedge c or posedge d) n++;
  initial begin #130 $display("%0d %b", falls, copy); $finish; end
endmodule
