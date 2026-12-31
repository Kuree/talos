// RUN: talos -emit-talos %s | talos-opt --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.ts && %t.ts | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// .triggered propagates through conditional expressions, local event copies,
// and arrays/structs of events passed by value (IEEE 1800-2023 15.5.3).
module top;
  typedef struct { int tag; event e; } wrap_t;

  event a, b;
  bit sel;
  event q[$] = '{a, b};
  event da[] = new[2];
  event arr[2];
  event m[string];
  wrap_t s;

  function automatic bit fired(input event e); return e.triggered; endfunction
  function automatic bit take_q(input event es[$]);
    return es[0].triggered;
  endfunction
  function automatic bit take_d(input event es[]);
    return es[0].triggered;
  endfunction
  function automatic bit take_a(input event es[2]);
    return es[1].triggered;
  endfunction
  function automatic bit take_m(input event es[string]);
    return es["k"].triggered;
  endfunction
  function automatic bit take_s(input wrap_t w);
    return w.e.triggered;
  endfunction

  int c_cond, c_local, c_star, c_q, c_d, c_a, c_m, c_s, c_pat, c_elem;
  // NAMES: always_comb {top.sel, trigger top.a, trigger top.b}
  always_comb if (fired(sel ? b : a)) c_cond++;
  // NAMES-NEXT: always_comb {top.sel, trigger top.a, trigger top.b}
  always_comb begin
    automatic event tmp = sel ? b : a;
    if (tmp.triggered) c_local++;
  end
  // NAMES-NEXT: @* {top.sel, trigger top.a, trigger top.b}
  always @* begin
    automatic event tmp = sel ? b : a;
    if (tmp.triggered) c_star++;
  end
  // NAMES-NEXT: always_comb {top.q, trigger top.q[0]}
  always_comb if (take_q(q)) c_q++;
  // NAMES-NEXT: always_comb {top.da, trigger top.da[0]}
  always_comb if (take_d(da)) c_d++;
  // NAMES-NEXT: always_comb {top.arr<0+64>, trigger top.arr<64+64>}
  always_comb if (take_a(arr)) c_a++;
  // NAMES-NEXT: always_comb {top.m, trigger top.m["k"]}
  always_comb if (take_m(m)) c_m++;
  // NAMES-NEXT: always_comb {top.s<0+32>, trigger top.s<32+64>}
  always_comb if (take_s(s)) c_s++;
  // NAMES-NEXT: always_comb {trigger top.a, trigger top.b}
  always_comb if (take_q('{a, b})) c_pat++;
  // NAMES-NEXT: always_comb {top.sel, trigger top.a, trigger top.b}
  always_comb begin
    automatic event loc[2];
    loc[0] = sel ? b : a;
    if (loc[0].triggered) c_elem++;
  end

  initial begin
    da[0] = a; da[1] = b;
    arr[0] = b; arr[1] = a;
    m["k"] = a;
    s = '{tag: 1, e: a};
    #1 ->a;
    #1 $display("r1 %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d",
                c_cond, c_local, c_star, c_q, c_d, c_a, c_m, c_s, c_pat, c_elem);
    #1 sel = 1;
    void'(q.pop_front());
    da[0] = b;
    arr[1] = b;
    m["k"] = b;
    s.e = b;
    #1 ->b;
    #1 $display("r2 %0d %0d %0d %0d %0d %0d %0d %0d %0d %0d",
                c_cond, c_local, c_star, c_q, c_d, c_a, c_m, c_s, c_pat, c_elem);
    $finish(0);
  end
endmodule

// CHECK: r1 1 1 1 1 1 1 1 1 1 1
// CHECK-NEXT: r2 2 2 2 2 2 2 2 2 1 2
