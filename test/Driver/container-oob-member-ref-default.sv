// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// IEEE 1800-2023 7.2.2, 7.4.5 Table 7-1, 7.8.6, 13.5.2: an out-of-bounds
// unpacked array element (or a member of it) passed by ref or const ref reads
// its explicit default (including a struct member's queue initializer), while
// in-bounds references stay live and out-of-bounds writes leave the array alone.
module top;
  typedef struct {
    int x = 42;
    int q[$] = '{13, 23};
  } R;
  typedef struct {
    R inner;
  } O;
  class Box;
    R arr[2];
  endclass

  R a[2];
  O o[2];
  R qa[$];
  R da[];
  R aa[logic [3:0]];
  Box box = new;
  int j = 3;
  int inb = 0;
  logic [3:0] badk = 4'bx001;

  function automatic int sz_q(const ref int q[$]);
    return q.size();
  endfunction
  function automatic int rd_x(const ref int x);
    return x;
  endfunction
  function automatic int sz_r(const ref R r);
    return r.q.size();
  endfunction
  function automatic int rd_rx(const ref R r);
    return r.x;
  endfunction
  task automatic wr_q(ref int q[$], output int after_sz);
    #1 q.push_back(99);
    after_sz = q.size();
  endtask
  task automatic task_sz(const ref int q[$], output int s);
    #1 s = q.size();
  endtask

  int t1, t2, t3;
  initial begin
    $display("direct %0d %0d %0d", a[j].q.size(), a[j].x, o[j].inner.q.size());
    $display("fixed %0d %0d %0d %0d %0d %0d",
             sz_q(a[j].q), rd_x(a[j].x), sz_r(a[j]), rd_rx(a[j]),
             sz_q(o[j].inner.q), rd_x(o[j].inner.x));
    $display("dyn %0d %0d %0d %0d %0d %0d",
             sz_q(qa[j].q), sz_r(qa[j]), sz_q(da[j].q), sz_r(da[j]),
             sz_q(aa[badk].q), sz_q(box.arr[j].q));
    task_sz(a[j].q, t1);
    wr_q(a[j].q, t2);
    wr_q(a[inb].q, t3);
    $display("task %0d %0d %0d %0d %0d",
             t1, t2, a[j].q.size(), t3, a[0].q.size());
  end
endmodule

// CHECK: direct 2 42 2
// CHECK-NEXT: fixed 2 42 2 42 2 42
// CHECK-NEXT: dyn 2 2 2 2 2 2
// CHECK-NEXT: task 2 3 2 3 3
