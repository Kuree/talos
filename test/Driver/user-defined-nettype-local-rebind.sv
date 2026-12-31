// RUN: talos -O0 %s -o %t0 && %t0 | FileCheck %s
// RUN: talos -O3 %s -o %t3 && %t3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %tb && %tb | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t2 && %t2 | FileCheck %s
// RUN: not talos -O3 -DEXTERNAL %s -o %t.err 2>&1 | FileCheck %s --check-prefix=ERROR

// IEEE 1800-2023 6.6.7: a net resolution function has no side effects, but may
// modify its own objects, including when a local handle passes through an
// instance property, local array, struct, or queue, or when a local variable
// or value formal first held an external handle and is overwritten before the
// write. Writes to handles coming from design storage, static properties, or
// external objects are still refused.

class Box;
  int x = 2;
  Box other;
endclass
class Holder;
  static Box sg = new;
endclass
typedef struct { Box b; } Wrap;

module top;
  Box g = new;
  Box g_arr[2];
  Wrap g_w;

  function automatic int formal_kill(Box p, input int d);
    int v = p.x;
    p = new;
    p.x = d + v;
    return p.x;
  endfunction

`ifdef EXTERNAL
  // ERROR-COUNT-7: error: net resolution function 'top.f_{{.*}}' changes an external object
  // ERROR-NOT: error:
  function automatic int f_alias(input int d[]);
    Box a = g;
    Box b = a;
    a = new;
    a = b;
    a.x = d[0];
    return a.x;
  endfunction
  function automatic int f_ext_member(input int d[]);
    g.other.x = d[0];
    return d[0];
  endfunction
  function automatic int f_ext_arr(input int d[]);
    g_arr[0].x = d[0];
    return d[0];
  endfunction
  function automatic int f_ext_struct(input int d[]);
    g_w.b.x = d[0];
    return d[0];
  endfunction
  function automatic int f_static_member(input int d[]);
    Holder h = new;
    h.sg.x = d[0];
    return d[0];
  endfunction
  function automatic int f_partial_kill(input int d[]);
    Box a = g;
    if (d[0] > 0) a = new;
    a.x = d[0];
    return a.x;
  endfunction
  function automatic int f_loop_continue(input int d[]);
    Box a = new;
    for (int i = 0; i < 2; i++) begin
      a.x = d[0];
      a = g;
      if (i == 0) continue;
      a = new;
    end
    return a.x;
  endfunction
  nettype int t0 with f_alias; t0 n0; assign n0 = 7;
  nettype int t1 with f_ext_member; t1 n1; assign n1 = 7;
  nettype int t2 with f_ext_arr; t2 n2; assign n2 = 7;
  nettype int t3 with f_ext_struct; t3 n3; assign n3 = 7;
  nettype int t4 with f_static_member; t4 n4; assign n4 = 7;
  nettype int t5 with f_partial_kill; t5 n5; assign n5 = 7;
  nettype int t6 with f_loop_continue; t6 n6; assign n6 = 7;
`else
  function automatic int f_member(input int d[]);
    Box a = new, b = new;
    b.other = b;
    a = b.other;
    a.x = d[0] + g.x;
    return a.x;
  endfunction
  function automatic int f_array(input int d[]);
    Box a = new, b = new;
    Box v[2];
    v[0] = b;
    a = v[0];
    a.x = d[0] + g.x;
    return a.x;
  endfunction
  function automatic int f_struct(input int d[]);
    Box a = new, b = new;
    Wrap w;
    w.b = b;
    a = w.b;
    a.x = d[0] + g.x;
    return a.x;
  endfunction
  function automatic int f_queue(input int d[]);
    Box a = new, b = new;
    Box q[$];
    q.push_back(b);
    a = q.pop_front();
    a.x = d[0] + g.x;
    return a.x;
  endfunction
  function automatic int f_own_ext_read(input int d[]);
    Box a = g;
    int v = a.x;
    a = new;
    a.x = d[0] + v + 1;
    return a.x;
  endfunction
  function automatic int f_write_then_ext(input int d[]);
    Box a = new;
    a.x = d[0] + g.x;
    a = g;
    return a.x + d[0];
  endfunction
  function automatic int f_block_kill(input int d[]);
    Box a = g;
    int v = a.x;
    if (d[0] > 0) begin
      a = new;
      a.x = d[0] + v;
      return a.x;
    end
    return 0;
  endfunction
  function automatic int f_formal_kill(input int d[]);
    return formal_kill(g, d[0]);
  endfunction
  nettype int t0 with f_member; t0 n0; assign n0 = 7;
  nettype int t1 with f_array; t1 n1; assign n1 = 7;
  nettype int t2 with f_struct; t2 n2; assign n2 = 7;
  nettype int t3 with f_queue; t3 n3; assign n3 = 7;
  nettype int t4 with f_own_ext_read; t4 n4; assign n4 = 7;
  nettype int t5 with f_write_then_ext; t5 n5; assign n5 = 7;
  nettype int t6 with f_block_kill; t6 n6; assign n6 = 7;
  nettype int t7 with f_formal_kill; t7 n7; assign n7 = 7;
  initial
    #1 $display("%0d %0d %0d %0d %0d %0d %0d %0d, %0d",
                n0, n1, n2, n3, n4, n5, n6, n7, g.x);
  // CHECK: 9 9 9 9 10 9 9 9, 2
`endif
endmodule
