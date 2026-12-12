// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval opt-level=2 timing=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s < %t.trace

// A completed initial procedure (lrm-2023.txt:14011-14013) cannot disturb
// future inversions. Its writes still preclude a whole-run tick bound.
// A later blocking or delayed nonblocking assignment remains a writer.
// CHECK: talos periodic signal proof: clocks=4 {{.*}}periodic-bits=0 exclusive-after-startup=2
module top;
  logic a, b, c, d;
  initial begin a = 1; a = 0; end
  initial #12 b = 0;
  initial c <= #12 1;
  initial d <= 0;
  always #5 a = ~a;
  always #7 b = ~b;
  always #9 c = ~c;
  always #11 d = ~d;
  int n;
  always @(posedge a) n <= n + 1;
  initial #60 $finish;
endmodule
