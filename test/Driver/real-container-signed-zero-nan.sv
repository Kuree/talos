// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk
// RUN: %t.chk | FileCheck %s

// Direct and ref stores expose the same bits to all readers (9.4.2).
class Box;
  real arr[2];
endclass

module top;
  real q[$] = {0.0};
  real a[int] = '{0: 0.0};
  Box box = new;
  real nzero = $bitstoreal(64'h8000000000000000);
  real qnan = $bitstoreal(64'h7ff8000000000001);

  int q_num, q_ev, a_num, a_ev, b_num, b_ev;
  bit [63:0] q_bits, a_bits, b_bits;

  always @* if ($time && q[0] == 0.0) q_num++;
  always @* q_bits = $realtobits(q[0]);
  always @(q[0]) q_ev++;
  always @* if ($time && a[0] == 0.0) a_num++;
  always @* a_bits = $realtobits(a[0]);
  always @(a[0]) a_ev++;
  always @($realtobits(box.arr[0])) b_bits = $realtobits(box.arr[0]);
  always @(box.arr[0]) begin
    if ($time && box.arr[0] == 0.0) b_num++;
    b_ev++;
  end

  task automatic write_ref(ref real r, input real v);
    r = v;
  endtask

  initial begin
    #1 q[0] = nzero; a[0] = nzero; box.arr[0] <= nzero;
    #1 $display("sign1 %0d/%0d/%h %0d/%0d/%h %0d/%0d/%h", q_num, q_ev, q_bits,
                a_num, a_ev, a_bits, b_num, b_ev, b_bits);
    #1 q[0] = 0.0; a[0] = 0.0; box.arr[0] <= 0.0;
    #1 $display("sign2 %0d/%0d/%h %0d/%0d/%h %0d/%0d/%h", q_num, q_ev, q_bits,
                a_num, a_ev, a_bits, b_num, b_ev, b_bits);
    #1 write_ref(q[0], nzero); write_ref(a[0], nzero); write_ref(box.arr[0], nzero);
    #1 $display("refsign %0d/%0d/%h %0d/%0d/%h %0d/%0d/%h", q_num, q_ev, q_bits,
                a_num, a_ev, a_bits, b_num, b_ev, b_bits);
    #1 q[0] = qnan; a[0] = qnan; box.arr[0] <= qnan;
    #1 q[0] = qnan; a[0] = qnan; box.arr[0] <= qnan;
    #1 write_ref(q[0], qnan); write_ref(a[0], qnan); write_ref(box.arr[0], qnan);
    #1 $display("nan %0d/%0d/%h %0d/%0d/%h %0d/%0d/%h", q_num, q_ev, q_bits,
                a_num, a_ev, a_bits, b_num, b_ev, b_bits);
    $finish;
  end
endmodule

// CHECK: sign1 1/1/8000000000000000 1/1/8000000000000000 1/1/8000000000000000
// CHECK-NEXT: sign2 2/2/0000000000000000 2/2/0000000000000000 2/2/0000000000000000
// CHECK-NEXT: refsign 3/3/8000000000000000 3/3/8000000000000000 3/3/8000000000000000
// CHECK-NEXT: nan 3/4/7ff8000000000001 3/4/7ff8000000000001 3/4/7ff8000000000001
