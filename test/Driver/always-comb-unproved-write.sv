// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s --check-prefix=CHECK --check-prefix=TWO
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR

// 9.2.2.2.1, 11.5.3. An always_comb write whose address is not proved excludes
// nothing and does not restart itself. Constant index proofs match what the
// running design computes in both four-state and two-state modes.
module top;
  function bit [1:0] ix_foreach(int n);
    foreach (ix_foreach[k]) ix_foreach[k] = n[k];
  endfunction
  function bit [1:0] ix_zero(int n);
    repeat (0) return ix_zero;
    return n;
  endfunction
  function bit [1:0] ix_short(int n);
    if (1 || ix_short) return n;
    return 0;
  endfunction
  function int proof_zero(int x);
    automatic int n = (1'bx === 1'b0) ? 0 : x;
    int s;
    repeat (0) return s;
    return n;
  endfunction
  function int proof_foreach(int x);
    automatic int n = (1'bx === 1'b0) ? 0 : x;
    bit [1:0] s;
    foreach (s[k]) s[k] = n[k];
    return s;
  endfunction

  bit [1:0][1:0] a, c;
  bit [1:0] b = 0, d = 2;
  int q[$] = '{10, 20};
  int q2[2][$] = '{'{10}, '{20}};
  int j = 1, sel = 0, runs = 0, qruns = 0;

  always_comb a[ix_foreach(1)][j] = a[0][0];
  always_comb c[ix_zero(1)][j] = c[0][0];
  always_comb begin
    runs++;
    b[sel] = ~b[0];
  end
  always_comb begin
    qruns++;
    q[sel] = q[0] + 1;
  end
  always_comb q2[ix_short(1)][0] = q2[0][0] + 5;

  initial begin
    #1 $display("init %b %b b=%b runs=%0d q=%0d,%0d qruns=%0d q2=%0d",
                a[1], c[1], b, runs, q[0], q[1], qruns, q2[1][0]);
    a[0][0] = 1;
    c[0][0] = 1;
    sel = 1;
    q2[0][0] = 30;
    #1 $display("step1 %b %b b=%b runs=%0d q=%0d,%0d qruns=%0d q2=%0d",
                a[1], c[1], b, runs, q[0], q[1], qruns, q2[1][0]);
    a[0][0] = 0;
    c[0][0] = 0;
    sel = 0;
    q2[0][0] = 40;
    #1 $display("step2 %b %b b=%b runs=%0d q=%0d,%0d qruns=%0d q2=%0d",
                a[1], c[1], b, runs, q[0], q[1], qruns, q2[1][0]);
    $display("proof %b %b", d[proof_zero(1)], d[proof_foreach(1)]);
  end
endmodule
// CHECK: init 00 00 b=01 runs=1 q=11,20 qruns=1 q2=15
// CHECK-NEXT: step1 10 10 b=01 runs=2 q=11,12 qruns=2 q2=35
// CHECK-NEXT: step2 00 00 b=00 runs=3 q=12,12 qruns=3 q2=45
// FOUR-NEXT: proof 1 1
// TWO-NEXT: proof 0 0
