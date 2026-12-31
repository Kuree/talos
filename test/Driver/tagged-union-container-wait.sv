// RUN: talos -O0 %s -o %t0 && %t0 | FileCheck %s
// RUN: talos -O3 %s -o %t3 && %t3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %tb && %tb | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t2 && %t2 | FileCheck %s

// IEEE 1800-2023 7.3.2, 8.4, 9.4.3, 13.5.2: a tagged union keeps each member
// in disjoint storage, so waits on a class property or ref argument holding a
// tagged union with containers wake on both whole-union replacement and
// in-place container mutations.

typedef struct { int q[$]; } box_s;
typedef union tagged {
  void Empty;
  int M;
  int Q[$];
  int D[];
  int A[string];
  box_s St;
  logic [135:0] Big;
} wide_u;
typedef union tagged {
  int Q[$];
} small_u;
typedef union tagged {
  int K;
  small_u Inner;
} nest_u;

class C;
  wide_u u;
  wide_u ua[2];
  small_u u1;
  nest_u un;
endclass

module top;
  C c, cn;
  wide_u v;

  function automatic int sz(wide_u x);
    case (x) matches
      tagged Q .q: return q.size();
      tagged D .d: return d.size();
      tagged A .a: return a.num();
      tagged St .s: return s.q.size();
      default: return -1;
    endcase
  endfunction

  function automatic int sz1(small_u x);
    case (x) matches
      tagged Q .q: return q.size();
      default: return -1;
    endcase
  endfunction

  function automatic int szn(nest_u x);
    case (x) matches
      tagged Inner .u: return sz1(u);
      default: return -1;
    endcase
  endfunction

  function automatic int szq(int q[$]);
    return q.size();
  endfunction

  task automatic wait_ref(ref wide_u r, input string tag);
    wait (sz(r) == 2);
    $display("%0t %s", $time, tag);
  endtask

  task automatic wait_ref_q(ref wide_u r, input string tag);
    wait (szq(r.Q) == 2);
    $display("%0t %s", $time, tag);
  endtask

  initial begin
    c = new;
    c.u = tagged Empty;
    c.ua[0] = tagged M 5;
    c.ua[1] = tagged Q '{1};
    c.u1 = tagged Q '{10};
    c.un = tagged K 0;
    v = tagged Q '{1};

    fork
      begin wait (sz(c.u) == 2); $display("%0t prop_inplace", $time); end
      begin wait (sz(c.ua[0]) == 2); $display("%0t prop_replace", $time); end
      begin wait (szq(c.ua[1].Q) == 2); $display("%0t prop_member", $time); end
      begin wait (sz1(c.u1) == 2); $display("%0t prop_small", $time); end
      begin wait (szn(c.un) == 2); $display("%0t prop_nest", $time); end
      begin wait (cn != null && sz(cn.u) == 2); $display("%0t prop_null", $time); end
      wait_ref(v, "ref_whole");
      wait_ref_q(v, "ref_member");
      wait_ref(c.u, "ref_prop_whole");
      wait_ref_q(c.ua[1], "ref_prop_member");
    join_none

    #1;
    c.u = tagged Q '{1};
    c.ua[0] = tagged D '{1};
    c.un = tagged Inner (tagged Q '{1});
    cn = new;
    cn.u = tagged A '{"k1": 1};
    #1;
    c.u.Q.push_back(2);
    c.ua[0] = tagged D '{1, 2};
    c.ua[1].Q.push_back(2);
    c.u1.Q.push_back(20);
    c.un.Inner.Q.push_back(2);
    cn.u.A["k2"] = 2;
    v.Q.push_back(2);
    #1;
    $display("%0t done", $time);
    $finish(0);
  end
endmodule

// CHECK-NOT: {{^1 }}
// CHECK-DAG: 2 prop_inplace
// CHECK-DAG: 2 prop_replace
// CHECK-DAG: 2 prop_member
// CHECK-DAG: 2 prop_small
// CHECK-DAG: 2 prop_nest
// CHECK-DAG: 2 prop_null
// CHECK-DAG: 2 ref_whole
// CHECK-DAG: 2 ref_member
// CHECK-DAG: 2 ref_prop_whole
// CHECK-DAG: 2 ref_prop_member
// CHECK: 3 done
