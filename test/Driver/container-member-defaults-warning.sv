// RUN: talos -O3 %s -o %t && %t > %t.out 2> %t.err
// RUN: FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc > %t.out 2> %t.err
// RUN: FileCheck %s < %t.out && FileCheck %s --check-prefix=WARN --implicit-check-not='warning:' < %t.err

// Reads of missing entries whose type has default members warn once for each
// place, also where one macro expansion holds two of them (IEEE 1800-2023
// 7.4.5, 7.8.6).
`define PAIR(A) A[1].q[0] + A[2].q[0]

module reader;
  typedef struct { int q[$] = '{5}; } row_t;
  row_t a[int];
  function automatic int get();
    return `PAIR(a);
  endfunction
endmodule

module top;
  reader first(), second();
  initial begin
    first.a[1].q = '{7};
    repeat (2) $display("%0d %0d", first.get(), second.get());
  end
  // CHECK-COUNT-2: 12 10
  // WARN-COUNT-2: warning: {{.*}}container-member-defaults-warning.sv:15: reading nonexistent associative array entry
endmodule
