// RUN: %talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: %talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: %talos -O3 --debug-check-wakeups %s -o %t.wake && %t.wake | FileCheck %s

// IEEE 1800-2023 10.6, 13.5.2: a write-only ref actual in procedural assign or
// force does not subscribe to the target variable, while its index and data
// inputs still trigger reevaluation.

class Box;
  int x;
  function new(int v = 0); x = v; endfunction
endclass

class Writer;
  virtual function void set_elem(ref int dst, input int val);
    dst = val;
  endfunction
endclass

module top;
  int k = 0, val = 1, da[2], df[2], dq[$] = '{0, 0}, dh[int];
  int a_arr, f_arr, a_idx, f_idx, a_q, a_h, a_box, a_meth;
  Box b1, b2, bq[$];
  Writer wr;

  function automatic void store_arr(ref int dst[2]); dst[k] = val; endfunction
  function automatic void store_elem(ref int dst); dst = val; endfunction
  function automatic void store_q(ref int dst[$]); dst[k] = val; endfunction
  function automatic void store_h(ref int dst[int]); dst[k] = val; endfunction
  function automatic int read_box(ref Box b); return (b != null) ? b.x : -1; endfunction

  function automatic int fa_arr(); store_arr(da); return int'($time); endfunction
  function automatic int ff_arr(); store_arr(df); return int'($time); endfunction
  function automatic int fa_idx(); store_elem(da[k]); return int'($time); endfunction
  function automatic int ff_idx(); store_elem(df[k]); return int'($time); endfunction
  function automatic int fa_q(); store_q(dq); return int'($time); endfunction
  function automatic int fa_h(); store_h(dh); return int'($time); endfunction
  function automatic int fa_box(); return read_box(bq[k]); endfunction
  function automatic int fa_meth(); wr.set_elem(da[k], val); return int'($time); endfunction

  initial begin
    b1 = new(10); b2 = new(20);
    bq = '{b1, b2};
    wr = new();
    assign a_arr = fa_arr();
    force f_arr = ff_arr();
    assign a_idx = fa_idx();
    force f_idx = ff_idx();
    assign a_q = fa_q();
    assign a_h = fa_h();
    assign a_box = fa_box();
    assign a_meth = fa_meth();
    // CHECK: t1 0 0 0 0 0 0 10 0 da=1,0 df=1,0 dq=1,0 dh=1
    #1 $display("t1 %0d %0d %0d %0d %0d %0d %0d %0d da=%0d,%0d df=%0d,%0d dq=%0d,%0d dh=%0d",
                a_arr, f_arr, a_idx, f_idx, a_q, a_h, a_box, a_meth,
                da[0], da[1], df[0], df[1], dq[0], dq[1], dh[0]);
    da[0] = 77; df[0] = 66; dq[0] = 88; dh[0] = 99;
    // CHECK: t2 0 0 0 0 0 0 10 0 da=77,0 df=66,0 dq=88,0 dh=99
    #1 $display("t2 %0d %0d %0d %0d %0d %0d %0d %0d da=%0d,%0d df=%0d,%0d dq=%0d,%0d dh=%0d",
                a_arr, f_arr, a_idx, f_idx, a_q, a_h, a_box, a_meth,
                da[0], da[1], df[0], df[1], dq[0], dq[1], dh[0]);
    b1.x = 15;
    // CHECK: t3 box=15
    #1 $display("t3 box=%0d", a_box);
    bq[0] = b2;
    // CHECK: t4 box=20
    #1 $display("t4 box=%0d", a_box);
    k = 1;
    // CHECK: t5 4 4 4 4 4 4 20 4 da=77,1 df=66,1 dq=88,1 dh=1
    #1 $display("t5 %0d %0d %0d %0d %0d %0d %0d %0d da=%0d,%0d df=%0d,%0d dq=%0d,%0d dh=%0d",
                a_arr, f_arr, a_idx, f_idx, a_q, a_h, a_box, a_meth,
                da[0], da[1], df[0], df[1], dq[0], dq[1], dh[1]);
    val = 5;
    // CHECK: t6 5 5 5 5 5 5 20 5 da=77,5 df=66,5 dq=88,5 dh=5
    #1 $display("t6 %0d %0d %0d %0d %0d %0d %0d %0d da=%0d,%0d df=%0d,%0d dq=%0d,%0d dh=%0d",
                a_arr, f_arr, a_idx, f_idx, a_q, a_h, a_box, a_meth,
                da[0], da[1], df[0], df[1], dq[0], dq[1], dh[1]);
  end
endmodule
