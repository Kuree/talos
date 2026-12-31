// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.full && %t.full | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Separate non-ANSI direction and data-type declarations of ref, const ref,
// and value formals in functions, tasks, and class methods, plus ANSI ref
// static formals in functions and tasks.
module top;
  int gx = 10;

  function automatic void fn_ref;
    ref dst;
    int dst;
    dst = dst + 3;
  endfunction

  function automatic int fn_const_ref;
    const ref src;
    int src;
    return src * 2;
  endfunction

  function automatic void fn_ref_array;
    ref arr;
    int arr[2];
    arr[1] = arr[0] + 5;
  endfunction

  function automatic void fn_ref_static(ref static int dst);
    dst = dst + 1;
  endfunction

  function automatic int fn_const_ref_static(const ref static int src);
    return src + 4;
  endfunction

  task automatic task_ref;
    ref dst;
    int dst;
    #1 dst = dst + 7;
  endtask

  task automatic task_const_ref;
    const ref src;
    int src;
    output out;
    int out;
    #1 out = src + 2;
  endtask

  task automatic task_inout;
    inout v;
    int v;
    #1 v = v + 9;
  endtask

  task automatic task_fork_in;
    input x;
    int x;
    output res;
    int res;
    fork
      #1 res = x + 11;
    join
  endtask

  task automatic task_wait_ref;
    ref dst;
    int dst;
    output seen;
    int seen;
    @(dst) seen = dst;
  endtask

  task automatic task_ref_static(ref static int dst);
    fork
      #1 dst = dst + 2;
    join_none
  endtask

  class C;
    function automatic void fn_m;
      ref dst;
      int dst;
      dst = dst + 4;
    endfunction
    task automatic task_m;
      ref dst;
      int dst;
      const ref add;
      int add;
      #1 dst = dst + add;
    endtask
  endclass

  function automatic void bump_private;
    ref dst;
    int dst;
    dst = dst + 1;
  endfunction

  function automatic int mos_delay_fn;
    int d = 1;
    bump_private(d);
    return d;
  endfunction

  reg a = 1'b1, g = 1'b1;
  wire y;
  nmos #(mos_delay_fn()) n1(y, a, g);

  initial begin
    automatic int x = 5;
    automatic int arr[2] = '{4, 0};
    automatic int out = 0, seen = 0, fres = 0;
    automatic C c = new;
    automatic int watch_v = 1;

    fn_ref(x);
    fn_ref_array(arr);
    fn_ref_static(gx);
    $display("FN:%0d %0d %0d %0d %0d", x, fn_const_ref(x), arr[1], gx, fn_const_ref_static(gx));

    task_ref(x);
    task_const_ref(x, out);
    task_inout(x);
    task_fork_in(6, fres);
    task_ref_static(gx);
    fork
      task_wait_ref(watch_v, seen);
      #1 watch_v = 42;
    join
    #2;
    $display("TASK:%0d %0d %0d %0d %0d", x, out, fres, seen, gx);

    c.fn_m(x);
    begin
      automatic int add3 = 3;
      c.task_m(x, add3);
    end
    $display("CLASS:%0d MOS:%b", x, y);
    $finish(0);
  end
endmodule

// CHECK: FN:8 16 9 11 15
// CHECK: TASK:24 17 17 42 13
// CHECK: CLASS:31 MOS:1
