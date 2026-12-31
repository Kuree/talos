// RUN: not talos -O3 %s -o %t.err 2>&1 | FileCheck %s

// IEEE 1800-2023 6.6.7: a net resolution function cannot modify objects held
// by design variables, static locals, or static class properties, even when
// those variables are assigned `new` in a procedure or via a ref argument
// rather than at their declaration.

class Box;
  int x;
endclass
class Holder;
  static Box sg;
endclass

module top;
  Box g_new;
  Box g_mk;
  Box g_ref;

  function automatic Box mk();
    Box t = new;
    return t;
  endfunction

  function automatic void make_ref(ref Box p);
    p = new;
  endfunction

  function automatic Box get_static_local();
    static Box s;
    return s;
  endfunction

  // CHECK-COUNT-5: error: net resolution function 'top.f_{{.*}}' changes an external object
  // CHECK-NOT: error:
  function automatic int f_new_later(input int d[]);
    Box a = g_new;
    if (a != null) a.x++;
    return d[0];
  endfunction

  function automatic int f_mk_later(input int d[]);
    Box a = g_mk;
    if (a != null) a.x++;
    return d[0];
  endfunction

  function automatic int f_ref_later(input int d[]);
    Box a = g_ref;
    if (a != null) a.x++;
    return d[0];
  endfunction

  function automatic int f_static_local(input int d[]);
    Box a = get_static_local();
    if (a != null) a.x++;
    return d[0];
  endfunction

  function automatic int f_class_static(input int d[]);
    Box a = Holder::sg;
    if (a != null) a.x++;
    return d[0];
  endfunction

  nettype int t0 with f_new_later; t0 n0; assign n0 = 1;
  nettype int t1 with f_mk_later; t1 n1; assign n1 = 1;
  nettype int t2 with f_ref_later; t2 n2; assign n2 = 1;
  nettype int t3 with f_static_local; t3 n3; assign n3 = 1;
  nettype int t4 with f_class_static; t4 n4; assign n4 = 1;

  initial begin
    g_new = new;
    g_mk = mk();
    make_ref(g_ref);
    get_static_local.s = new;
    Holder::sg = new;
  end
endmodule
