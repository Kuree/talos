// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vr && %t.vr | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vf && %t.vf | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// IEEE 1800-2023 37.12, 37.27: a named event array has no vpiScope relation,
// so --vpi=full resolves its initializer's lexical scope from the declaring
// scope's vpiNamedEventArray relation across modules, packages, interfaces,
// generate blocks, classes, subroutines, procedural blocks, and 2D arrays.
package P;
  event pa, pb;
  event pq[2] = '{pa, pb};
endpackage

interface Ifc;
  event ia, ib;
  event iq[2] = '{ia, ib};
endinterface

class C;
  static event ca, cb;
  static event cq[2] = '{ca, cb};
endclass

module top;
  Ifc ifc();
  event a, b;
  function automatic event pick(int k);
    return k ? b : a;
  endfunction
  event q[2] = '{a, b};
  event q2d[2][2] = '{'{pick(0), pick(1)}, '{pick(1), pick(0)}};
  if (1) begin : gen_blk
    event qg[2] = '{pick(0), pick(1)};
  end
  task automatic check_static(output int seen);
    static event qt[2] = '{pick(0), pick(1)};
    begin : blk
      static event qb[2] = '{pick(0), pick(1)};
      seen = qt[0].triggered + qb[0].triggered;
    end
  endtask

  initial #0 forever @* fork $display("fork %0d=%0d", $time, q[0].triggered); join

  initial begin
    static event qu[2] = '{a, b};
    int seen;
    #1 ->a; ->P::pa; ->ifc.ia; ->C::ca;
    #0 check_static(seen);
       $display("t1 %0d %0d %0d %0d %0d %0d %0d %0d",
                q[0].triggered, q2d[0][0].triggered, gen_blk.qg[0].triggered,
                P::pq[0].triggered, ifc.iq[0].triggered, C::cq[0].triggered,
                qu[0].triggered, seen);
    #1 ->b;
    #0 $display("t2 %0d %0d", q[0].triggered, q[1].triggered);
    #1 ->a;
    #1 $display("END");
    $finish(0);
  end

  // CHECK: fork 1=1
  // CHECK: t1 1 1 1 1 1 1 1 2
  // CHECK: fork 2=0
  // CHECK: t2 0 1
  // CHECK: fork 3=1
  // CHECK: END
endmodule
