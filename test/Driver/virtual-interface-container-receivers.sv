// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

typedef bit [2:0][48:0] P;
typedef struct packed { logic [73:0] n; } PS;
typedef union packed { bit [8:0] n; } PU;
typedef int A[2];
typedef struct { int n; } S;
typedef union { int n; } U;
typedef int Q[$];

interface Bus;
  class C;
    int val;
    function P fp(); return P'(val); endfunction
    function PS fs(); return PS'(val); endfunction
    function PU fu(); return PU'(val); endfunction
    function A fa(); return '{0, val}; endfunction
    function S frec(); return '{val}; endfunction
    function U fun(); U u; u.n = val; return u; endfunction
    function Q fq(); return '{val}; endfunction
  endclass
  C q[$], d[], a[int];
  initial begin
    automatic C tmp = new;
    q.push_back(tmp);
    d = '{tmp};
    a[0] = tmp;
  end
endinterface

module top;
  Bus a(), b();
  virtual Bus v;
  P p;
  PS ps;
  PU pu;
  A arr;
  S rec;
  U u;
  Q q;
  initial begin
    v = b;
    #1 b.q[0].val = 5;
    p = v.q[0].fp();
    ps = v.d[0].fs();
    pu = v.a[0].fu();
    arr = v.a[0].fa();
    rec = v.d[0].frec();
    u = v.q[0].fun();
    q = v.d[0].fq();
    // CHECK: 5 5 5 5 5 5 5
    $display("%0d %0d %0d %0d %0d %0d %0d", p, ps.n, pu.n, arr[1], rec.n, u.n, q[0]);
  end
endmodule
