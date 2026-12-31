// RUN: %talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: %talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s --check-prefix=CHECK-TWO
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: %talos -O3 --debug-check-wakeups %s -o %t.wake && %t.wake | FileCheck %s

// IEEE 1800-2023 7.10.1, 9.2.2.2.1, 9.4.2.2, 10.6, 11.4.14.4: both bounds of a
// queue slice and streaming with-range are watched by inferred waits.

module top;
  int q[$] = '{1, 2, 4};
  int a[4] = '{1, 2, 4, 8};
  int lo = 0;
  logic [3:0] hi = 1;
  int w = 1;
  int c, l, s, pa, pf, qe;
  logic [127:0] sy, sz;

  function automatic int qsum();
    return q[lo:hi].sum();
  endfunction

  always_comb c = qsum();
  always_latch l = q[lo:hi].sum();
  always @* s = q[lo:hi].sum();
  always_comb qe = q[lo:$].sum();
  always_comb sy = {>>{a with [lo:hi]}};
  always_comb sz = {>>{a with [lo +: w]}};

  task automatic show(string tag);
    $display("%s %0d %0d %0d %0d %0d %0d %0h %0h",
             tag, c, l, s, pa, pf, qe, sy, sz);
  endtask

  initial begin
    assign pa = qsum();
    force pf = qsum();
    #1 q.push_back(8);
    // CHECK: t1 3 3 3 3 3 15 1000000020000000000000000 1000000000000000000000000
    // CHECK-TWO: t1 3 3 3 3 3 15 1000000020000000000000000 1000000000000000000000000
    #1 show("t1");
    hi = 2; w = 2;
    // CHECK: t2 7 7 7 7 7 15 1000000020000000400000000 1000000020000000000000000
    // CHECK-TWO: t2 7 7 7 7 7 15 1000000020000000400000000 1000000020000000000000000
    #1 show("t2");
    lo = 1;
    // CHECK: t3 6 6 6 6 6 14 2000000040000000000000000 2000000040000000000000000
    // CHECK-TWO: t3 6 6 6 6 6 14 2000000040000000000000000 2000000040000000000000000
    #1 show("t3");
    lo = 2;
    // CHECK: t4 4 4 4 4 4 12 4000000000000000000000000 4000000080000000000000000
    // CHECK-TWO: t4 4 4 4 4 4 12 4000000000000000000000000 4000000080000000000000000
    #1 show("t4");
    hi = 4'b0x01;
    // CHECK: t5 0 0 0 0 0 12 0 4000000080000000000000000
    // CHECK-TWO: t5 0 0 0 0 0 12 4000000020000000000000000 4000000080000000000000000
    #1 show("t5");
  end
endmodule
