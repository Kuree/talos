// RUN: talos -O3 %s -o %t && %t > %t.out 2> %t.err
// RUN: FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc > %t.out 2> %t.err
// RUN: FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err

// The two reads in the expansion and the two nested subscripts each
// warn once, across calls and specializations (7.8.6).
`define PAIR(A) (A[1] + A[2])
module reader #(int N);
  int a[int], b[int][int];
  function automatic int get();
    int x;
    x = `PAIR(a);
    return x + b[N][0];
  endfunction
endmodule

module top;
  reader #(1) first();
  reader #(2) second();
  initial begin
    first.a[1] = 7;
    second.a[2] = 9;
    repeat (2) $display("%0d %0d", first.get(), second.get());
  end
  // CHECK-COUNT-2: 7 9
  // WARN: warning: {{.*}}associative-warning-expanded.sv:13: reading nonexistent associative array entry
  // WARN-COUNT-2: warning: {{.*}}associative-warning-expanded.sv:14: reading nonexistent associative array entry
  // WARN: warning: {{.*}}associative-warning-expanded.sv:13: reading nonexistent associative array entry
endmodule
