// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.3.5, 11.5.3, 25.5.4: an index with side effects
// in a virtual-interface modport expression is evaluated once per evaluation
// across reads, writes (=, <=, +=, ++), always_comb, @*, $monitor, and ports,
// including a port with constant operands. always_comb and @* wait for the
// handles and the index, and not for the signals of the interface (9.2.2.2.1,
// 25.9).
// CHECK-NOT: FAIL
// CHECK: MON_CALL t=0
// CHECK-NEXT: mon=12
// CHECK-NEXT: MON_CALL t=2
// CHECK-NEXT: mon=a5
// CHECK-NEXT: MON_CALL t=3
// CHECK-NEXT: mon=b6
// CHECK-NEXT: comb=6:2,8:3,
// CHECK-NEXT: PASS

package P;
  typedef struct packed { logic [3:0] a; logic [3:0] d; } S;
  typedef logic [7:0] Q[2];
  typedef S M[2];
  typedef struct { int x; int y; } Rec;
endpackage

interface I;
  import P::*;
  logic [3:0] a, d, n0, n1;
  S raw;
  logic [7:0] q0, q1;
  Rec arr[2];
  int sel_i;
  modport rw(
    input .p({a, d}),
    input .pat(S'{a, d}),
    input .fixed({4'ha, 4'hb}),
    input .sum(a + d),
    input .rep({2{a, d}}),
    input .cond(a[0] ? a : d),
    input .rec(arr[sel_i].x),
    output .o({a, d}),
    output .opat(S'{a, d}),
    output .q(Q'{q0, q1}),
    output .z(M'{raw, S'{n0, n1}})
  );
endinterface

interface CIf;
  logic [3:0] a, d;
  modport rw(input .p({a, d}));
endinterface

interface MIf;
  logic [3:0] a, d;
  modport rw(input .p({a, d}), output .o({a, d}));
endinterface

class Helper;
  logic [7:0] seen;
  function new(input logic [7:0] x, output logic [7:0] y);
    seen = x;
    y = 8'hbe;
  endfunction
  task automatic m_inout(inout logic [7:0] x);
    x = x ^ 8'hff;
  endtask
endclass

module port_mod(input logic [7:0] in_p, output logic [7:0] out_p);
  assign out_p = in_p + 8'h01;
endmodule

module top;
  import P::*;
  I i0(), i1();
  CIf c0(), c1();
  MIf m0(), m1();
  virtual I.rw vifs[2] = '{i0, i1};
  virtual CIf.rw cvifs[2] = '{c0, c1};
  virtual MIf.rw mvifs[2] = '{m0, m1};
  virtual I.rw vq[$];
  virtual I.rw vaa[int];

  int tog = 0, calls = 0, gcalls = 0;
  function automatic int pick();
    int r = tog;
    tog = 1 - tog;
    calls++;
    return r;
  endfunction
  function automatic int pick_g(int k);
    gcalls++;
    return k;
  endfunction

  // Port connection through a function evaluating a modport expression.
  int port_calls = 0, port_trig = 0;
  function automatic int f_port();
    port_calls++;
    return 0;
  endfunction
  function automatic logic [7:0] read_for_port(int t);
    return t ? vifs[f_port()].p : 8'h00;
  endfunction
  logic [7:0] port_out;
  port_mod u_port(.in_p(read_for_port(port_trig)), .out_p(port_out));

  // Check one call per change of the index or handle.
  int comb_idx = 0, comb_calls = 0;
  function automatic int f_comb();
    comb_calls++;
    return comb_idx;
  endfunction
  logic [1:0] comb_y;
  string comb_log = "";
  always_comb begin
    comb_y = cvifs[f_comb()].p[1:0];
    if ($time) comb_log = {comb_log, $sformatf("%0d:%0d,", $time, comb_y)};
  end

  // always @* testing single index call per wakeup.
  int star_calls = 0, star_idx = 0;
  function automatic int f_star();
    star_calls++;
    return star_idx;
  endfunction
  logic [7:0] star_y;
  always @* star_y = cvifs[f_star()].p;

  // $monitor testing single index call at install and per change.
  int mon_idx = 0;
  function automatic int f_mon(int k);
    $display("MON_CALL t=%0d", $time);
    return k;
  endfunction

  task automatic t_in(input logic [7:0] x);
    if (x !== 8'h56) $display("FAIL t_in %h", x);
  endtask
  task automatic t_out(output logic [7:0] x);
    x = 8'h3a;
  endtask
  task automatic t_inout(inout logic [7:0] x);
    #1 x = x + 8'h11;
  endtask
  function automatic void fn_out(output logic [7:0] x);
    x = 8'h7c;
  endfunction
  function automatic void fn_inout(inout logic [7:0] x);
    x = x + 8'h01;
  endfunction

  initial begin
    automatic logic [7:0] v8, r1, r3;
    automatic logic [15:0] v16;
    automatic logic [3:0] v4, r4;
    automatic logic [1:0] r2;
    automatic int rv, k, qi, prev_comb, prev_star, prev_port;
    automatic Helper h;

    vq = '{i0, i1};
    vaa[0] = i0;
    vaa[1] = i1;
    i0.a = 4'h1; i0.d = 4'h2;
    i1.a = 4'h8; i1.d = 4'h9;
    i0.arr[0].x = 111; i0.arr[1].x = 222; i0.sel_i = 1;
    i1.arr[0].x = 333; i1.arr[1].x = 444; i1.sel_i = 0;
    c0.a = 4'h1; c0.d = 4'h1;
    c1.a = 4'h2; c1.d = 4'h2;
    m0.a = 4'h1; m0.d = 4'h2;
    m1.a = 4'h3; m1.d = 4'h4;

    $monitor("mon=%h", mvifs[f_mon(mon_idx)].p);

    // Reads with alternating index (catches any double evaluation immediately).
    tog = 0; calls = 0;
    r1 = vifs[pick()].p;
    r2 = vifs[pick()].p[1:0];
    r3 = vifs[pick()].pat;
    r4 = vifs[pick()].sum;
    v16 = vifs[pick()].rep;
    v4 = vifs[pick()].cond;
    rv = vifs[pick()].rec;
    v8 = vifs[vifs[pick()].p[0]].p;
    if (vifs[pick()].fixed !== 8'hab)
      $display("FAIL_CONST");
    if (r1 !== 8'h12 || r2 !== 2'd1 || r3 !== 8'h12 || r4 !== 4'h1 ||
        v16 !== 16'h1212 || v4 !== 4'h9 || rv !== 222 || v8 !== 8'h89 ||
        calls !== 9)
      $display("FAIL_READS %h %0d %h %h %h %h %0d %h c=%0d",
               r1, r2, r3, r4, v16, v4, rv, v8, calls);

    // Queue, assoc array, and post-increment receivers.
    tog = 0; calls = 0; k = 0;
    if (vq[pick()].p !== 8'h12 || vaa[pick()].p !== 8'h89 ||
        vifs[k++].p !== 8'h12 || k !== 1 || calls !== 2)
      $display("FAIL_RECV k=%0d c=%0d", k, calls);

    // Blocking writes (=) including part select, pattern, dynamic index, slice.
    tog = 0; calls = 0; gcalls = 0;
    vifs[pick()].o = 8'ha5;
    vifs[pick()].o[5:2] = 4'h5;
    vifs[pick()].opat = S'{4'h3, 4'h5};
    vifs[pick()].z[1] = S'{4'h3, 4'h7};
    qi = 1;
    vifs[pick()].q[pick_g(qi)] = 8'h99;
    vifs[pick()].q[0:1] = '{8'h11, 8'h22};
    vifs[k++].o = 8'h56;
    if (i0.a !== 4'h3 || i0.d !== 4'h5 || i1.a !== 4'h5 || i1.d !== 4'h6 ||
        i1.n0 !== 4'h3 || i1.n1 !== 4'h7 || i0.q1 !== 8'h99 ||
        i1.q0 !== 8'h11 || i1.q1 !== 8'h22 || calls !== 6 || gcalls !== 1 ||
        k !== 2)
      $display("FAIL_WR i0=%h%h i1=%h%h n=%h%h q=%h,%h,%h c=%0d g=%0d k=%0d",
               i0.a, i0.d, i1.a, i1.d, i1.n0, i1.n1, i0.q1, i1.q0, i1.q1,
               calls, gcalls, k);

    // Nonblocking writes (<=) including part select and pattern index.
    tog = 0; calls = 0;
    vifs[pick()].o <= 8'h46;
    vifs[pick()].o[5:2] <= 4'ha;
    vifs[pick()].q[pick_g(0)] <= 8'h88;
    #1;
    if (i0.a !== 4'h4 || i0.d !== 4'h6 || i1.a !== 4'h6 || i1.d !== 4'ha ||
        i0.q0 !== 8'h88 || calls !== 3 || gcalls !== 2)
      $display("FAIL_NB i0=%h%h i1=%h%h q0=%h c=%0d g=%0d",
               i0.a, i0.d, i1.a, i1.d, i0.q0, calls, gcalls);

    // Compound writes (+=, ++).
    tog = 0; calls = 0;
    vifs[pick()].o += 8'h11;
    vifs[pick()].o[5:2] += 4'h1;
    vifs[pick()].o++;
    vifs[pick()].q[pick_g(1)] += 8'h02;
    if (i0.a !== 4'h5 || i0.d !== 4'h8 || i1.a !== 4'h6 || i1.d !== 4'he ||
        i1.q1 !== 8'h24 || calls !== 4 || gcalls !== 3)
      $display("FAIL_CMP i0=%h%h i1=%h%h q1=%h c=%0d g=%0d",
               i0.a, i0.d, i1.a, i1.d, i1.q1, calls, gcalls);

    // Subroutine, constructor, class method, $sscanf, and module ports (9 calls).
    i0.a = 4'h5; i0.d = 4'h6;
    i1.a = 4'h2; i1.d = 4'h1;
    tog = 0; calls = 0;
    t_in(vifs[pick()].p);
    t_out(vifs[pick()].o);
    t_inout(vifs[pick()].o);
    fn_out(vifs[pick()].o);
    fn_inout(vifs[pick()].o);
    h = new(vifs[pick()].p, vifs[pick()].o);
    h.m_inout(vifs[pick()].o);
    void'($sscanf("4c", "%h", vifs[pick()].o));
    if (h.seen !== 8'h7c || i0.a !== 4'h4 || i0.d !== 4'hc ||
        i1.a !== 4'h8 || i1.d !== 4'h3 || calls !== 9)
      $display("FAIL_PORTS seen=%h i0=%h%h i1=%h%h c=%0d",
               h.seen, i0.a, i0.d, i1.a, i1.d, calls);

    prev_port = port_calls;
    port_trig = 1;
    #0;
    if (port_calls - prev_port !== 1 || port_out !== 8'h4d)
      $display("FAIL_MODPORT calls=%0d out=%h", port_calls - prev_port, port_out);

    // Trigger $monitor changes and check exact always_comb & @* wakeups.
    mvifs[0].o = 8'ha5;
    #1;
    mvifs[0].o = 8'hb6;
    prev_comb = comb_calls;
    prev_star = star_calls;
    c0.a = 4'hf;
    #1;
    if (comb_calls - prev_comb !== 0 || star_calls - prev_star !== 0)
      $display("FAIL_UNSEL_A comb=%0d star=%0d",
               comb_calls - prev_comb, star_calls - prev_star);

    prev_comb = comb_calls;
    c0.d[3:2] = 2'b11;
    #1;
    if (comb_calls - prev_comb !== 0)
      $display("FAIL_UNSEL_DHI comb=%0d", comb_calls - prev_comb);

    prev_comb = comb_calls;
    c0.d[1:0] = 2'b11;
    #1;
    if (comb_calls - prev_comb !== 0 || comb_y !== 2'd1)
      $display("FAIL_SEL_DLO comb=%0d y=%0d", comb_calls - prev_comb, comb_y);

    prev_comb = comb_calls;
    comb_idx = 1;
    #1;
    if (comb_calls - prev_comb !== 1 || comb_y !== 2'd2)
      $display("FAIL_IDX comb=%0d y=%0d", comb_calls - prev_comb, comb_y);

    prev_comb = comb_calls;
    c1.a = 4'he;
    #1;
    if (comb_calls - prev_comb !== 0)
      $display("FAIL_UNSEL_C1A comb=%0d", comb_calls - prev_comb);

    prev_comb = comb_calls;
    prev_star = star_calls;
    star_idx = 1;
    cvifs[1] = c0;
    #1;
    if (comb_calls - prev_comb !== 1 || comb_y !== 2'd3)
      $display("FAIL_VIF comb=%0d y=%0d", comb_calls - prev_comb, comb_y);

    if (star_calls - prev_star !== 1 || star_y !== 8'hff)
      $display("FAIL_STAR calls=%0d y=%h", star_calls - prev_star, star_y);

    $display("comb=%s", comb_log);
    $display("PASS");
    $finish(0);
  end
endmodule
